#include "adapter.h"
#include "vsync-notification.h"
#include "gpu-scanout-builder.h"

/* Only Rendered records are on the context token table. Submit removes a
   record atomically and transfers its owned refs to A830_JOB (Queued/Issued).
   DMA private data carries a context+sequence token, never the prepared pointer.
   Cancel/Destroy can therefore discard unsubmitted work without stale pointers
   or releasing a packet that the GPU may still read. */
typedef struct { LIST_ENTRY Entry; SINGLE_LIST_ENTRY HashEntry; A830_DMA Dma; } A830_RENDERED;
static PSINGLE_LIST_ENTRY RenderBucket(A830_ADAPTER *a,const A830_DMA *token) {
    return &a->RenderBuckets[(((ULONG_PTR)token->Context>>4)^token->Sequence)%RTL_NUMBER_OF(a->RenderBuckets)];
}
/* ContextLock protects the index and context lifetime, before TokenLock. */
static VOID UnindexRendered(A830_ADAPTER *a,A830_RENDERED *record) {
    PSINGLE_LIST_ENTRY link=RenderBucket(a,&record->Dma);
    while(link->Next && link->Next!=&record->HashEntry)link=link->Next;
    if(link->Next)link->Next=record->HashEntry.Next;
}
static BOOLEAN HardwareJob(const A830_DMA *dma){return dma->Operation==5 || dma->Operation==7;}
static BOOLEAN TakeRendered(A830_ADAPTER *a,const A830_DMA *token,A830_DMA *out) {
    BOOLEAN found=FALSE;KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    PSINGLE_LIST_ENTRY link=RenderBucket(a,token);
    while(link->Next) {
        A830_RENDERED *record=CONTAINING_RECORD(link->Next,A830_RENDERED,HashEntry);
        if(record->Dma.Context!=token->Context || record->Dma.Sequence!=token->Sequence){link=link->Next;continue;}
        A830_CONTEXT *c=record->Dma.Context;KeAcquireSpinLockAtDpcLevel(&c->TokenLock);
        link->Next=record->HashEntry.Next;RemoveEntryList(&record->Entry);*out=record->Dma;
        ExFreeToNPagedLookasideList(&c->RenderPool,record);found=TRUE;
        KeReleaseSpinLockFromDpcLevel(&c->TokenLock);break;
    }
    KeReleaseSpinLock(&a->ContextLock,old);return found;
}
VOID A830CancelRendered(A830_ADAPTER *a,const A830_DMA *token) {
    if(token->Operation!=5 || !token->Context)return;
    A830_JOB job={0};if(TakeRendered(a,token,&job.Dma))A830FinishJob(&job,FALSE);
}
VOID A830CancelRenderedClient(A830_ADAPTER *a,PEPROCESS process,ULONGLONG lease) {
    if(!a || !process)return;
    LIST_ENTRY cancelled;InitializeListHead(&cancelled);
    KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
        A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);if(c->Process!=process)continue;
        KeAcquireSpinLockAtDpcLevel(&c->TokenLock);
        if(c->ClientLease==lease) {
            /* This also revokes a Render still preparing BO refs, before it
               has published its token. Its publication rechecks Closing. */
            c->Closing=TRUE;
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            if(!InterlockedCompareExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED,0))
                InterlockedIncrement((volatile LONG *)&page->Generation);
            KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
        }
        PLIST_ENTRY v=c->Rendered.Flink;
        while(v!=&c->Rendered) {
            A830_RENDERED *record=CONTAINING_RECORD(v,A830_RENDERED,Entry);v=v->Flink;
            if(record->Dma.Lease==lease){UnindexRendered(a,record);RemoveEntryList(&record->Entry);InsertTailList(&cancelled,&record->Entry);}
        }
        KeReleaseSpinLockFromDpcLevel(&c->TokenLock);
    }
    KeReleaseSpinLock(&a->ContextLock,old);
    while(!IsListEmpty(&cancelled)) {
        A830_RENDERED *record=CONTAINING_RECORD(RemoveHeadList(&cancelled),A830_RENDERED,Entry);
        A830_JOB job={0};job.Dma=record->Dma;ExFreeToNPagedLookasideList(&job.Dma.Context->RenderPool,record);A830FinishJob(&job,FALSE);
    }
}
NTSTATUS A830ContextStart(A830_CONTEXT *c,A830_CONTEXT_DATA *data) {
    NTSTATUS status=GpuAllocateCached(&c->CompletionBuffer,PAGE_SIZE);if(!NT_SUCCESS(status))return status;
    __try {c->CompletionMap=MmMapLockedPagesSpecifyCache(c->CompletionBuffer.Mdl,UserMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute|MdlMappingNoWrite);}
    __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
    if(!c->CompletionMap){GpuFree(&c->CompletionBuffer);return NT_SUCCESS(status)?STATUS_INSUFFICIENT_RESOURCES:status;}
    ExInitializeNPagedLookasideList(&c->RenderPool,NULL,NULL,POOL_NX_ALLOCATION,sizeof(A830_RENDERED),GPU_TAG,0);
    A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;page->Generation=(ULONG)c->Adapter->Generation;
    data->CompletionPage=(ULONGLONG)c->CompletionMap;
    KIRQL old;KeAcquireSpinLock(&c->Adapter->ContextLock,&old);InsertTailList(&c->Adapter->Contexts,&c->Entry);KeReleaseSpinLock(&c->Adapter->ContextLock,old);
    return STATUS_SUCCESS;
}
VOID A830ContextStop(A830_CONTEXT *c) {
    LIST_ENTRY cancelled;InitializeListHead(&cancelled);
    KIRQL old;KeAcquireSpinLock(&c->Adapter->ContextLock,&old);
    KeAcquireSpinLockAtDpcLevel(&c->TokenLock);c->Closing=TRUE;
    if(c->CompletionBuffer.Mdl)RemoveEntryList(&c->Entry);
    while(!IsListEmpty(&c->Rendered)) {
        PLIST_ENTRY entry=RemoveHeadList(&c->Rendered);UnindexRendered(c->Adapter,CONTAINING_RECORD(entry,A830_RENDERED,Entry));InsertTailList(&cancelled,entry);
    }
    KeReleaseSpinLockFromDpcLevel(&c->TokenLock);KeReleaseSpinLock(&c->Adapter->ContextLock,old);
    while(!IsListEmpty(&cancelled)) {
        A830_RENDERED *record=CONTAINING_RECORD(RemoveHeadList(&cancelled),A830_RENDERED,Entry);
        A830_JOB job={0};job.Dma=record->Dma;ExFreeToNPagedLookasideList(&job.Dma.Context->RenderPool,record);A830FinishJob(&job,FALSE);
    }
    /* Only jobs already transferred to Submit remain; their refs are released
       by actual fence retirement or quiesced reset, never by a counter reset. */
    InterlockedIncrement(&c->Adapter->ContextDrainCount);
    ExWaitForRundownProtectionRelease(&c->Jobs);
    InterlockedDecrement(&c->Adapter->ContextDrainCount);
    if(c->CompletionBuffer.Mdl)ExDeleteNPagedLookasideList(&c->RenderPool);
    if(c->CompletionMap) {
        KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=c->Process;
        if(attach)KeStackAttachProcess(c->Process,&state);
        MmUnmapLockedPages(c->CompletionMap,c->CompletionBuffer.Mdl);
        if(attach)KeUnstackDetachProcess(&state);
    }
    GpuFree(&c->CompletionBuffer);
}
VOID A830FinishJob(A830_JOB *job,BOOLEAN signal) {
    A830ReleasePaging(&job->Dma);
    A830_CONTEXT *c=job->Dma.Context;
    if(c) {
        A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
        if(signal && !c->Adapter->Stopping && !c->Adapter->Failed) {
            if(!job->HardwareFence)InterlockedExchange64((volatile LONG64 *)&page->Completed,job->Dma.Sequence);
        }
        else {InterlockedExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED);InterlockedIncrement((volatile LONG *)&page->Generation);}
        KeMemoryBarrier();
    }
    A830ReleasePrepared(job->Dma.Prepared);job->Dma.Prepared=NULL;
    PKEVENT event=job->Dma.Completion;job->Dma.Completion=NULL;
    if(event){KeSetEvent(event,IO_NO_INCREMENT,FALSE);ObDereferenceObject(event);}
    if(c){ExReleaseRundownProtection(&c->Jobs);job->Dma.Context=NULL;}
}
static VOID CancelIncoming(A830_ADAPTER *a,const A830_DMA *dma) {
    if(dma->Operation==7){A830_JOB job={0};job.Dma=*dma;A830FinishJob(&job,FALSE);}
    else A830CancelRendered(a,dma);
}
VOID A830RecycleJob(A830_ADAPTER *a,A830_JOB *job) {
    if(!HardwareJob(&job->Dma))InterlockedDecrement(&a->CpuBarriers);
    if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);
    else ExInterlockedInsertTailList(&a->Free,&job->Entry,&a->QueueLock);
}
NTSTATUS APIENTRY A830Render(HANDLE context,DXGKARG_RENDER *p) {
    A830_CONTEXT *ctx=context;
    const ULONG header=(ULONG)FIELD_OFFSET(A830_BATCH_COMMAND,Commands);
    if(p->CommandLength>=header &&
        p->CommandLength<=sizeof(A830_BATCH_COMMAND) && !p->MultipassOffset && !p->PatchLocationListInSize) {
        if(p->DmaSize<p->CommandLength || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        __try {RtlCopyMemory(p->pDmaBuffer,p->pCommand,p->CommandLength);}
        __except(EXCEPTION_EXECUTE_HANDLER){return GetExceptionCode();}
        const A830_BATCH_COMMAND *batch=p->pDmaBuffer;
        if(batch->Version==A830_ABI_VERSION && batch->Operation==A830_OP_CLIENT) {
            if(!batch->Count || batch->Count>256 || batch->Reserved || !batch->Lease ||
                p->CommandLength!=header+batch->Count*sizeof(GPU_SUBMIT) || !ctx->Completion)return STATUS_INVALID_PARAMETER;
            A830_DMA *dma=p->pDmaBufferPrivateData;RtlZeroMemory(dma,sizeof(*dma));
            dma->Operation=5;dma->Process=ctx->Process;dma->Lease=batch->Lease;dma->Count=batch->Count;
            dma->Completion=ctx->Completion;
            if(!batch->Fence || !ctx->CompletionBuffer.Cpu)return STATUS_INVALID_PARAMETER;
            A830_COMPLETION *page=(PVOID)ctx->CompletionBuffer.Cpu;
            if(batch->Fence<=page->Submitted || page->Status || !ExAcquireRundownProtection(&ctx->Jobs))return STATUS_DEVICE_REMOVED;
            KIRQL gate;KeAcquireSpinLock(&ctx->TokenLock,&gate);
            BOOLEAN revoked=ctx->Closing || (ctx->ClientLease && ctx->ClientLease!=batch->Lease);
            if(!revoked)ctx->ClientLease=batch->Lease;
            KeReleaseSpinLock(&ctx->TokenLock,gate);
            if(revoked){ExReleaseRundownProtection(&ctx->Jobs);return STATUS_DEVICE_REMOVED;}
            NTSTATUS prepared=A830Prepare(ctx->Process,batch->Lease,batch->Commands,batch->Count,&dma->Prepared);
            if(!NT_SUCCESS(prepared)){ExReleaseRundownProtection(&ctx->Jobs);return prepared;}
            dma->Context=ctx;dma->Sequence=batch->Fence;
            A830_RENDERED *record=ExAllocateFromNPagedLookasideList(&ctx->RenderPool);
            if(!record){A830ReleasePrepared(dma->Prepared);dma->Prepared=NULL;ExReleaseRundownProtection(&ctx->Jobs);return STATUS_INSUFFICIENT_RESOURCES;}
            record->Dma=*dma;ObReferenceObject(record->Dma.Completion);
            KIRQL old;KeAcquireSpinLock(&ctx->Adapter->ContextLock,&old);KeAcquireSpinLockAtDpcLevel(&ctx->TokenLock);
            if(ctx->Closing || batch->Fence<=page->Submitted || page->Status) {
                KeReleaseSpinLockFromDpcLevel(&ctx->TokenLock);KeReleaseSpinLock(&ctx->Adapter->ContextLock,old);A830_JOB cancelled={0};cancelled.Dma=record->Dma;
                ExFreeToNPagedLookasideList(&ctx->RenderPool,record);dma->Context=NULL;dma->Prepared=NULL;dma->Completion=NULL;A830FinishJob(&cancelled,FALSE);return STATUS_DEVICE_REMOVED;
            }
            InsertTailList(&ctx->Rendered,&record->Entry);PushEntryList(RenderBucket(ctx->Adapter,&record->Dma),&record->HashEntry);
            InterlockedExchange64((volatile LONG64 *)&page->Submitted,batch->Fence);
            KeReleaseSpinLockFromDpcLevel(&ctx->TokenLock);KeReleaseSpinLock(&ctx->Adapter->ContextLock,old);
            dma->Prepared=NULL;dma->Completion=NULL;
            p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+p->CommandLength;
            p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(*dma);
            return STATUS_SUCCESS;
        }
    }
    if(p->CommandLength!=sizeof(A830_COMMAND) || p->MultipassOffset || p->PatchLocationListInSize)return STATUS_INVALID_PARAMETER;
    if(p->DmaSize<sizeof(A830_COMMAND) || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    __try { RtlCopyMemory(p->pDmaBuffer,p->pCommand,sizeof(A830_COMMAND)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return GetExceptionCode();}
    A830_COMMAND *c=p->pDmaBuffer;
    if(c->Version!=A830_ABI_VERSION || c->Operation!=A830_OP_FILL || c->Allocation>=p->AllocationListSize ||
        !c->Bytes || c->Bytes>4096 || ((c->Offset|c->Bytes)&3))return STATUS_INVALID_PARAMETER;
    if(!p->PatchLocationListOutSize || !p->pPatchLocationListOut)return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    D3DDDI_PATCHLOCATIONLIST *patch=p->pPatchLocationListOut;
    RtlZeroMemory(patch,sizeof(*patch));patch->AllocationIndex=c->Allocation;
    patch->PatchOffset=FIELD_OFFSET(A830_COMMAND,Offset);patch->AllocationOffset=c->Offset;
    p->pPatchLocationListOut++;
    DXGKARG_PATCH initial={0};initial.pDmaBuffer=p->pDmaBuffer;initial.DmaBufferSize=p->DmaSize;
    initial.pDmaBufferPrivateData=p->pDmaBufferPrivateData;initial.DmaBufferPrivateDataSize=p->DmaBufferPrivateDataSize;
    initial.pAllocationList=p->pAllocationList;initial.AllocationListSize=p->AllocationListSize;
    initial.DmaBufferSubmissionEndOffset=sizeof(A830_COMMAND);
    NTSTATUS status=A830Patch(ctx->Adapter,&initial);if(!NT_SUCCESS(status))return status;
    p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+sizeof(A830_COMMAND);
    p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(A830_DMA);
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830Patch(HANDLE adapter,const DXGKARG_PATCH *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->Flags.Paging)return STATUS_SUCCESS;
    if(p->DmaBufferPrivateDataSubmissionEndOffset>=p->DmaBufferPrivateDataSubmissionStartOffset &&
       p->DmaBufferPrivateDataSubmissionEndOffset<=p->DmaBufferPrivateDataSize &&
       (p->DmaBufferPrivateDataSubmissionEndOffset-p->DmaBufferPrivateDataSubmissionStartOffset)>=sizeof(A830_DMA)) {
        A830_DMA *dma=(A830_DMA *)((PUCHAR)p->pDmaBufferPrivateData+p->DmaBufferPrivateDataSubmissionStartOffset);
        if(dma->Operation==12 || dma->Operation==13) {
            if(p->DmaBufferSubmissionStartOffset>p->DmaBufferSubmissionEndOffset ||
               p->DmaBufferSubmissionEndOffset>p->DmaBufferSize)return STATUS_INVALID_PARAMETER;
            if(p->pAllocationList && p->AllocationListSize>DXGK_PRESENT_DESTINATION_INDEX) {
                if(dma->Operation==12) {
                    const DXGK_ALLOCATIONLIST *s=p->pAllocationList+DXGK_PRESENT_SOURCE_INDEX;
                    if(s->hDeviceSpecificAllocation) {
                        dma->Source=s->hDeviceSpecificAllocation;
                        dma->SrcSegment=s->SegmentId;
                        dma->SrcPhysical=(ULONGLONG)s->PhysicalAddress.QuadPart;
                    }
                }
                const DXGK_ALLOCATIONLIST *d=p->pAllocationList+DXGK_PRESENT_DESTINATION_INDEX;
                if(d->hDeviceSpecificAllocation) {
                    dma->Destination=d->hDeviceSpecificAllocation;
                    dma->DstSegment=d->SegmentId;
                    dma->DstPhysical=(ULONGLONG)d->PhysicalAddress.QuadPart;
                }
            }
            return STATUS_SUCCESS;
        }
        if(dma->Operation==5) {
            /* CLIENT IBs use fixed GPU virtual addresses and have no relocations.
               VidSch may submit a nonzero command-buffer subrange (for example
               after Present); only its bounds matter, not an artificial start=0. */
            if(p->DmaBufferSubmissionStartOffset>p->DmaBufferSubmissionEndOffset ||
                p->DmaBufferSubmissionEndOffset>p->DmaBufferSize ||
                !dma->Process || !dma->Lease || !dma->Count || dma->Count>256)
                return STATUS_INVALID_PARAMETER;
            return STATUS_SUCCESS;
        }
    }
    if(p->DmaBufferSubmissionStartOffset || p->DmaBufferSubmissionEndOffset!=sizeof(A830_COMMAND) ||
        p->DmaBufferSize<sizeof(A830_COMMAND) || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_INVALID_PARAMETER;
    const A830_COMMAND *c=p->pDmaBuffer;
    if(c->Version!=A830_ABI_VERSION || c->Operation!=A830_OP_FILL || c->Allocation>=p->AllocationListSize ||
        !c->Bytes || c->Bytes>4096 || ((c->Offset|c->Bytes)&3))return STATUS_INVALID_PARAMETER;
    const DXGK_ALLOCATIONLIST *entry=p->pAllocationList+c->Allocation;
    A830_ALLOCATION *allocation=entry->hDeviceSpecificAllocation;
    if(!allocation || !entry->WriteOperation || entry->SegmentId!=1 || c->Offset>allocation->Resource.Size || c->Bytes>allocation->Resource.Size-c->Offset)return STATUS_INVALID_PARAMETER;
    ULONGLONG offset=entry->PhysicalAddress.QuadPart;
    if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
    if(offset>A830_SEGMENT_BYTES || c->Offset>A830_SEGMENT_BYTES-offset || c->Bytes>A830_SEGMENT_BYTES-offset-c->Offset)return STATUS_INVALID_PARAMETER;
    A830_DMA *dma=p->pDmaBufferPrivateData;RtlZeroMemory(dma,sizeof(*dma));
    dma->Operation=1;dma->Offset=(ULONG)offset+c->Offset;dma->Bytes=c->Bytes;dma->Value=c->Value;
    return STATUS_SUCCESS;
}
BOOLEAN A830InterruptComplete(PVOID context) {
    A830_ADAPTER *a=context;
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu || a->Stopping || a->Failed)return FALSE;
    ULONGLONG completed=*(volatile ULONGLONG *)a->Hardware.Memory.Cpu;
    KeMemoryBarrier();
    BOOLEAN signaled=FALSE;
    while(a->IrqRead!=a->IrqWrite) {
        KeMemoryBarrier();ULONG slot=a->IrqRead%RTL_NUMBER_OF(a->IrqRecords);
        if(a->IrqRecords[slot].HardwareFence>completed)break;
        DXGKARGCB_NOTIFY_INTERRUPT_DATA notification={0};notification.InterruptType=DXGK_INTERRUPT_DMA_COMPLETED;
        notification.Flags.EvaluateLegacyMonitoredFences=1;
        notification.DmaCompleted.SubmissionFenceId=a->IrqRecords[slot].Fence;
        notification.DmaCompleted.NodeOrdinal=a->IrqRecords[slot].Node;
        A830_CONTEXT *c=a->IrqRecords[slot].Context;
        if(c) {
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            InterlockedExchange64((volatile LONG64 *)&page->Completed,a->IrqRecords[slot].Sequence);
        }
        A830PublishFence(&a->Completed[a->IrqRecords[slot].Node],a->IrqRecords[slot].Fence);
        a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&notification);

        InterlockedIncrement((volatile LONG *)&a->IrqRead);
        signaled=TRUE;
    }
    if(signaled) {
        InterlockedExchange(&a->SchedulerDpcPending,1);
        a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
    }
    return signaled;
}
/* Caller holds QueueLock. Ring records are single-producer, ISR consumes only
   fully published records and never takes a PASSIVE/DISPATCH spin lock. */
static NTSTATUS IssueJob(A830_ADAPTER *a,A830_JOB *job,PBOOLEAN wake) {
    if(a->IrqWrite-a->IrqNotified>=RTL_NUMBER_OF(a->IrqRecords))return STATUS_DEVICE_BUSY;
    NTSTATUS status;
    if(job->Dma.Operation==7) {
        GPU_IB ib={job->Dma.CommandAddress,job->Dma.Bytes/4};
        status=GpuSubmitRootBatch(&a->Hardware,&ib,1,job->Dma.Root,(ULONGLONG)job->Dma.Context);
        if(NT_SUCCESS(status))job->HardwareFence=a->Hardware.Submitted;
    } else status=job->Dma.Prepared?A830Issue(job->Dma.Prepared,&job->HardwareFence):STATUS_INVALID_PARAMETER;
    if(!NT_SUCCESS(status))return status;
    ULONG slot=a->IrqWrite%RTL_NUMBER_OF(a->IrqRecords);
    a->IrqRecords[slot].HardwareFence=job->HardwareFence;a->IrqRecords[slot].Fence=job->Fence;a->IrqRecords[slot].Node=job->Node;
    a->IrqRecords[slot].Context=job->Dma.Context;a->IrqRecords[slot].Sequence=job->Dma.Sequence;
    /* Transfer the owned event reference; DPC never dereferences a retired context. */
    a->IrqRecords[slot].Completion=job->Dma.Completion;job->Dma.Completion=NULL;
    KeMemoryBarrier();InterlockedIncrement((volatile LONG *)&a->IrqWrite);
    KeMemoryBarrier();
    if(a->Hardware.Memory.Cpu && *(volatile ULONGLONG *)a->Hardware.Memory.Cpu>=job->HardwareFence) {
        BOOLEAN result=FALSE;
        a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
        if(wake)*wake=TRUE;
    }
    return STATUS_SUCCESS;
}
VOID A830DrainCompletionNotifications(A830_ADAPTER *a,BOOLEAN stopped) {
    KIRQL old;KeAcquireSpinLock(&a->CompletionNotifyLock,&old);
    ULONG end=stopped?a->IrqWrite:a->IrqRead;KeMemoryBarrier();
    if(stopped)InterlockedExchange((volatile LONG *)&a->IrqRead,(LONG)end);
    PKEVENT previous=NULL;
    while(a->IrqNotified!=end) {
        ULONG slot=a->IrqNotified%RTL_NUMBER_OF(a->IrqRecords);
        PKEVENT event=a->IrqRecords[slot].Completion;a->IrqRecords[slot].Completion=NULL;
        if(event){if(event!=previous)KeSetEvent(event,IO_NO_INCREMENT,FALSE);previous=event;ObDereferenceObject(event);}
        KeMemoryBarrier();InterlockedIncrement((volatile LONG *)&a->IrqNotified);
    }
    KeReleaseSpinLock(&a->CompletionNotifyLock,old);
}
NTSTATUS APIENTRY A830Submit(HANDLE adapter,const DXGKARG_SUBMITCOMMAND *p) {
    A830_ADAPTER *a=adapter;
    ULONG node=p->hContext?((A830_CONTEXT *)p->hContext)->Node:p->NodeOrdinal;
    /* Publish the accepted WDDM fence before any command can complete.
       QueueLock also prevents an older concurrent caller from moving it back. */
    BOOLEAN valid=!p->EngineOrdinal && node<A830_NODE_COUNT &&
        p->DmaBufferPrivateDataSubmissionEndOffset>=p->DmaBufferPrivateDataSubmissionStartOffset &&
        (p->DmaBufferPrivateDataSubmissionEndOffset-p->DmaBufferPrivateDataSubmissionStartOffset)==sizeof(A830_DMA) &&
        p->DmaBufferPrivateDataSubmissionEndOffset<=p->DmaBufferPrivateDataSize;
    KIRQL publish;KeAcquireSpinLock(&a->QueueLock,&publish);
    if(node<A830_NODE_COUNT)A830PublishFence(&a->LastSubmitted[node],p->SubmissionFenceId);
    PLIST_ENTRY entry=valid && !IsListEmpty(&a->Free)?RemoveHeadList(&a->Free):NULL;
    KeReleaseSpinLock(&a->QueueLock,publish);
    /* SubmitCommand must never return an error: VidSch treats one as 0x119. */
    if(!valid){
        A830SetFailure(a,STATUS_INVALID_PARAMETER);
        if(node<A830_NODE_COUNT)InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);
        KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
    }
    A830_DMA *srcDma=(A830_DMA *)((PUCHAR)p->pDmaBufferPrivateData+p->DmaBufferPrivateDataSubmissionStartOffset);
    A830_JOB *job=entry?CONTAINING_RECORD(entry,A830_JOB,Entry):ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,sizeof(A830_JOB),GPU_TAG);
    if(!job){
        A830SetFailure(a,STATUS_INSUFFICIENT_RESOURCES);
        CancelIncoming(a,srcDma);
        InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
    }
    job->Dynamic=!entry;job->HardwareFence=0;job->Fence=p->SubmissionFenceId;job->Node=node;
    RtlCopyMemory(&job->Dma,srcDma,sizeof(job->Dma));
    if(job->Dma.Context && job->Dma.Operation!=7) {
        A830_DMA token=job->Dma;
        if(!TakeRendered(a,&token,&job->Dma)) {
            /* Context teardown/Cancel already owns this token. Do not access
               the context pointer or a prepared allocation after lookup fails. */
            job->Dma.Context=NULL;job->Dma.Prepared=NULL;job->Dma.Completion=NULL;job->Dma.Operation=0;
            A830SetFailure(a,STATUS_DEVICE_REMOVED);InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);
            if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);else ExInterlockedInsertTailList(&a->Free,&job->Entry,&a->QueueLock);
            KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
        }
    }
    /* Render owns these refs until Submit transfers them; Cancel releases
       unsubmitted DMA data. Ordinary paging packets have no Context. */
    if(job->Dma.Completion && !job->Dma.Context)ObReferenceObject(job->Dma.Completion);
    if(!HardwareJob(&job->Dma))InterlockedIncrement(&a->CpuBarriers);
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    NTSTATUS issued=STATUS_DEVICE_BUSY;BOOLEAN wake=FALSE;
    BOOLEAN wasEmpty=IsListEmpty(&a->Inflight);
    if(!a->Stopping && !a->Failed && (job->Dma.Prepared || job->Dma.Operation==7) &&
       !a->CpuBarriers && !a->WorkerBusy && IsListEmpty(&a->Pending) &&
       ReadAcquire(&a->Hardware.HostRailsIdle)==0)
        issued=IssueJob(a,job,&wake);
    if(NT_SUCCESS(issued)) {
        InsertTailList(&a->Inflight,&job->Entry);
        /* 从空闲首次快速派发时始终唤醒 Worker，确保 2ms 高分辨率在途兜底定时器立即布防，杜绝硬中断竞态漏通知导致 50ms+ 卡顿 */
        if(wasEmpty)wake=TRUE;
    }
    else {InsertTailList(&a->Pending,&job->Entry);wake=TRUE;}
    KeReleaseSpinLock(&a->QueueLock,old);
    if(wake)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830SubmitVirtual(HANDLE adapter,const DXGKARG_SUBMITCOMMANDVIRTUAL *p) {
    A830_ADAPTER *a=adapter;A830_CONTEXT *c=p->hContext;NTSTATUS status=STATUS_INVALID_PARAMETER;
    ULONG node=c?c->Node:p->NodeOrdinal;
    if(p->Flags.Paging) {
        if(!c || c->Adapter!=a || node>=A830_NODE_COUNT || p->DmaBufferPrivateDataSize!=sizeof(A830_DMA))goto fail;
        const A830_DMA *dma=p->pDmaBufferPrivateData;
        if(!dma || (dma->Operation!=0 && dma->Operation!=2 && dma->Operation!=3 && dma->Operation!=8 &&
            (dma->Operation<9 || dma->Operation>11)))goto fail;
        A830_DMA paging=*dma;paging.Root=(ULONGLONG)InterlockedCompareExchange64((volatile LONG64 *)&c->PagingRoot,0,0);
        DXGKARG_SUBMITCOMMAND submit={0};submit.pDmaBufferPrivateData=&paging;submit.DmaBufferPrivateDataSize=sizeof(paging);
        submit.DmaBufferPrivateDataSubmissionEndOffset=sizeof(A830_DMA);submit.SubmissionFenceId=p->SubmissionFenceId;submit.Flags=p->Flags;submit.NodeOrdinal=node;
        return A830Submit(a,&submit);
    }
    if(!c || c->Adapter!=a){status=STATUS_INVALID_HANDLE;goto fail;}
    if(!c->Virtual || !c->AddressSpace || !c->CompletionBuffer.Cpu || node!=1){status=STATUS_INVALID_DEVICE_STATE;goto fail;}
    if(!p->DmaBufferSize ||
       ((p->DmaBufferSize|p->DmaBufferVirtualAddress)&3) || p->DmaBufferSize/4>0xfffff ||
       p->DmaBufferVirtualAddress<GPU_CLIENT_VA_BASE || p->DmaBufferVirtualAddress>=0x8000000000ULL ||
       p->DmaBufferSize>0x8000000000ULL-p->DmaBufferVirtualAddress){status=STATUS_INVALID_USER_BUFFER;goto fail;}
    A830_PROCESS *process=c->AddressSpace;
    KeWaitForSingleObject(&process->Lock,Executive,KernelMode,FALSE,NULL);
    ULONGLONG root=process->Root;status=A830SyncKernelMappings(a,process,root,FALSE);
    KeReleaseMutex(&process->Lock,FALSE);if(!NT_SUCCESS(status))goto fail;
    A830_DMA dma={0};dma.Operation=7;dma.Context=c;dma.CommandAddress=p->DmaBufferVirtualAddress;
    dma.Root=root;dma.Bytes=p->DmaBufferSize;dma.Completion=c->Completion;
    KIRQL old;KeAcquireSpinLock(&c->TokenLock,&old);A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
    if(c->Closing || page->Status || page->Submitted>=MAXLONG || !ExAcquireRundownProtection(&c->Jobs)) {
        KeReleaseSpinLock(&c->TokenLock,old);status=STATUS_DEVICE_REMOVED;goto fail;
    }
    dma.Sequence=page->Submitted+1;InterlockedExchange64((volatile LONG64 *)&page->Submitted,dma.Sequence);
    ObReferenceObject(dma.Completion);KeReleaseSpinLock(&c->TokenLock,old);
    DXGKARG_SUBMITCOMMAND submit={0};submit.pDmaBufferPrivateData=&dma;submit.DmaBufferPrivateDataSize=sizeof(dma);
    submit.DmaBufferPrivateDataSubmissionEndOffset=sizeof(dma);submit.SubmissionFenceId=p->SubmissionFenceId;submit.NodeOrdinal=node;
    return A830Submit(a,&submit);
fail:
    if(node<A830_NODE_COUNT) {
        A830PublishFence(&a->LastSubmitted[node],p->SubmissionFenceId);
        InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);
    }
    A830SetFailure(a,status);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
}
typedef struct { A830_ADAPTER *Adapter; PULONG Boundaries; } A830_FENCE_SNAPSHOT;
static BOOLEAN FreezeAtInterrupt(PVOID context) {
    A830_FENCE_SNAPSHOT *snapshot=context;A830_ADAPTER *a=snapshot->Adapter;
    /* Called with QueueLock and the hardware interrupt lock held. Stop
       completion notifications before taking the stable reset boundary. */
    InterlockedExchange(&a->Stopping,1);
    for(ULONG node=0;node<A830_NODE_COUNT;node++) {
        snapshot->Boundaries[node]=A830FenceLatest(a->LastSubmitted[node],a->Completed[node]);
        a->LastSubmitted[node]=snapshot->Boundaries[node];
    }
    return TRUE;
}
VOID A830FreezeFences(A830_ADAPTER *a,ULONG boundaries[A830_NODE_COUNT]) {
    A830_FENCE_SNAPSHOT snapshot={a,boundaries};KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,FreezeAtInterrupt,&snapshot,0,&result);
    if(!NT_SUCCESS(status))FreezeAtInterrupt(&snapshot);
    KeReleaseSpinLock(&a->QueueLock,old);
}
static BOOLEAN Notify(PVOID context) {
    A830_ADAPTER *a=context;
    a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&a->Notify);
    InterlockedExchange(&a->SchedulerDpcPending,1);
    return a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
}
VOID QcomGpuScanoutNotifyFence(PVOID context);
static VOID Signal(A830_ADAPTER *a) {
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,Notify,a,0,&result);
    if(!NT_SUCCESS(status))A830SetFailure(a,status);
}
static BOOLEAN TakePreemption(A830_ADAPTER *a,PULONG node,PULONG fence) {
    if(!a->PreemptPending)return FALSE;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    BOOLEAN ready=a->PreemptPending && IsListEmpty(&a->Pending) && IsListEmpty(&a->Inflight);
    if(ready) {
        for(*node=0;*node<A830_NODE_COUNT;(*node)++)if(a->PreemptPending&(1L<<*node))break;
        *fence=a->Preemption[*node];InterlockedAnd(&a->PreemptPending,~(1L<<*node));
    }
    KeReleaseSpinLock(&a->QueueLock,old);return ready;
}
/* Stopping is only a REQUEST. Until StopWorker has joined this thread and
   returned from GpuStop, the GPU may still read every pinned object. */
static BOOLEAN MayRetire(A830_ADAPTER *a,A830_JOB *job,ULONGLONG completed,BOOLEAN stopped) {
    if(stopped)return TRUE;
    if(ReadAcquire(&a->Stopping) || ReadAcquire(&a->Failed))return FALSE;
    return job->HardwareFence<=completed && !A830FenceAfter(job->Fence,a->Completed[job->Node]);
}
static VOID RetireJobs(A830_ADAPTER *a,BOOLEAN stopped) {
    if(!stopped && (ReadAcquire(&a->Stopping) || ReadAcquire(&a->Failed)))return;
    ULONGLONG completed=!stopped && a->Hardware.Memory.Cpu?*(volatile ULONGLONG *)a->Hardware.Memory.Cpu:0;
    KeMemoryBarrier();
    if(!stopped) {
        ULONG read=a->IrqRead,write=a->IrqWrite;
        if(read!=write) {
            KeMemoryBarrier();
            if(a->IrqRecords[read%RTL_NUMBER_OF(a->IrqRecords)].HardwareFence<=completed) {
                BOOLEAN result=FALSE;
                NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
                if(!NT_SUCCESS(status)){A830SetFailure(a,status);return;}
                if(result) {
                    InterlockedIncrement64(&a->Hardware.StatRetireRescue);
                    if(a->Hardware.Online && !a->Stopping && InterlockedIncrement(&a->Hardware.IrqMissStreak)>=4)
                        InterlockedExchange(&a->Hardware.IrqDegraded,1);
                }
                completed=a->Hardware.Memory.Cpu?*(volatile ULONGLONG *)a->Hardware.Memory.Cpu:0;
            }
        }
    }
    LIST_ENTRY retired,freeJobs;InitializeListHead(&retired);InitializeListHead(&freeJobs);
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    while(!IsListEmpty(&a->Inflight)) {
        A830_JOB *job=CONTAINING_RECORD(a->Inflight.Flink,A830_JOB,Entry);
        if(!MayRetire(a,job,completed,stopped))break;
        InsertTailList(&retired,RemoveHeadList(&a->Inflight));
    }
    KeReleaseSpinLock(&a->QueueLock,old);
    while(!IsListEmpty(&retired)) {
        A830_JOB *job=CONTAINING_RECORD(RemoveHeadList(&retired),A830_JOB,Entry);
        A830FinishJob(job,TRUE);
        if(!HardwareJob(&job->Dma))InterlockedDecrement(&a->CpuBarriers);
        if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);else InsertTailList(&freeJobs,&job->Entry);
    }
    if(!IsListEmpty(&freeJobs)) {
        KeAcquireSpinLock(&a->QueueLock,&old);
        while(!IsListEmpty(&freeJobs))InsertTailList(&a->Free,RemoveHeadList(&freeJobs));
        KeReleaseSpinLock(&a->QueueLock,old);
    }
    QcomGpuScanoutNotifyFence(a);
}
VOID A830RetireStopped(A830_ADAPTER *a) {
    NT_ASSERT(a->Stopping && !a->Thread && !a->Hardware.Online);
    RetireJobs(a,TRUE);
}
BOOLEAN A830NotifyVsync(PVOID context) {
    A830_ADAPTER *a=context;DXGKARGCB_NOTIFY_INTERRUPT_DATA notification;
    DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO legacy;DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO2 modern;
    A830BuildVsyncNotification((DXGK_INTERRUPT_TYPE)ReadAcquire(&a->VsyncNotificationType),
        a->ScanoutAddress,a->ScanoutPresentId,&notification,&legacy,&modern);
    a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&notification);
    InterlockedExchange(&a->SchedulerDpcPending,1);
    return a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
}
static BOOLEAN A830NotifyExtVsync(PVOID context) {
    A830_ADAPTER *a=context;DXGKARGCB_NOTIFY_INTERRUPT_DATA notification;
    DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO legacy;DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO2 modern;
    DXGK_INTERRUPT_TYPE type=(DXGK_INTERRUPT_TYPE)ReadAcquire(&a->VsyncNotificationType);
    ULONGLONG addr=(ULONGLONG)ReadAcquire64((volatile LONG64 *)&a->ExtScanoutAddress);
    ULONGLONG pid=(ULONGLONG)ReadAcquire64((volatile LONG64 *)&a->ExtScanoutPresentId);
    A830BuildVsyncNotification(type,addr,pid,&notification,&legacy,&modern);
    if(type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2)
        notification.CrtcVsyncWithMultiPlaneOverlay2.VidPnTargetId=1;
    else if(type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY)
        notification.CrtcVsyncWithMultiPlaneOverlay.VidPnTargetId=1;
    else
        notification.CrtcVsync.VidPnTargetId=1;
    a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&notification);
    InterlockedExchange(&a->SchedulerDpcPending,1);
    return a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
}
typedef struct {
    PUCHAR Cpu;
    ULONGLONG GpuAddr;
    SIZE_T Size;
    ULONG Width,Height,Pitch,Format,Bpp;
    PMDL Mdl,TempMdl;
    BOOLEAN Cached;
} A830_SURFACE_VIEW;

static NTSTATUS ResolveAllocSurface(A830_ADAPTER *a,A830_ALLOCATION *alloc,ULONG seg,ULONGLONG phys,A830_SURFACE_VIEW *out) {
    RtlZeroMemory(out,sizeof(*out));
    if(!alloc)return STATUS_INVALID_PARAMETER;
    out->Width=alloc->Resource.Width;
    out->Height=alloc->Resource.Height;
    out->Pitch=alloc->Resource.Pitch;
    out->Format=alloc->Resource.Format;
    out->Bpp=A830PixelBytes(out->Format);
    if(!out->Width || !out->Height || !out->Pitch || !out->Bpp)return STATUS_INVALID_PARAMETER;
    if(alloc->Buffer.Mdl && alloc->Buffer.Cpu) {
        out->Cpu=alloc->Buffer.Cpu;
        out->GpuAddr=alloc->Buffer.Address;
        out->Size=alloc->Buffer.Size;
        out->Mdl=alloc->Buffer.Mdl;
        out->Cached=alloc->Buffer.Cached;
        return STATUS_SUCCESS;
    }
    SIZE_T bytes=alloc->Resource.Size;
    if(!bytes)return STATUS_INVALID_PARAMETER;
    if(!seg && alloc->Resident.SegmentId) {
        seg=alloc->Resident.SegmentId;
        phys=alloc->Resident.SegmentOffset;
    }
    if(seg==1) {
        ULONGLONG off=phys;
        if(off>=A830_SEGMENT_ADDRESS)off-=A830_SEGMENT_ADDRESS;
        if(off>A830_SEGMENT_BYTES || bytes>A830_SEGMENT_BYTES-off)return STATUS_INVALID_ADDRESS;
        out->Cpu=a->Memory.Segment.Cpu+(SIZE_T)off;
        out->GpuAddr=A830_SEGMENT_ADDRESS+off;
        out->Size=bytes;
        out->Cached=FALSE;
        return STATUS_SUCCESS;
    }
    if(seg==2) {
        PVOID map=NULL;PMDL mdl=NULL;
        NTSTATUS st=A830MapSharedCpu(a,phys,bytes,&map,&mdl);
        if(!NT_SUCCESS(st))return st;
        out->Cpu=map;out->TempMdl=mdl;out->Mdl=mdl;
        out->GpuAddr=(phys>=A830_SHARED_ADDRESS)?phys:(A830_SHARED_ADDRESS+phys);
        out->Size=bytes;
        out->Cached=TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static VOID ReleaseSurfaceView(A830_SURFACE_VIEW *v) {
    if(v->TempMdl) {
        MmUnmapLockedPages(v->Cpu,v->TempMdl);
        IoFreeMdl(v->TempMdl);
        v->TempMdl=NULL;v->Mdl=NULL;v->Cpu=NULL;
    }
}

static __forceinline BOOLEAN IsBgraFormat(ULONG fmt) {
    return fmt==D3DDDIFMT_A8R8G8B8 || fmt==D3DDDIFMT_X8R8G8B8;
}

static VOID BltRectCpu(const A830_SURFACE_VIEW *s,const A830_SURFACE_VIEW *d,
    RECT srcR,RECT dstR,RECT clip,BOOLEAN sameAlloc) {
    LONG sw=srcR.right-srcR.left,sh=srcR.bottom-srcR.top;
    LONG dw=dstR.right-dstR.left,dh=dstR.bottom-dstR.top;
    if(sw<=0 || sh<=0 || dw<=0 || dh<=0)return;
    if(clip.left<dstR.left)clip.left=dstR.left;
    if(clip.top<dstR.top)clip.top=dstR.top;
    if(clip.right>dstR.right)clip.right=dstR.right;
    if(clip.bottom>dstR.bottom)clip.bottom=dstR.bottom;
    if(clip.left<0)clip.left=0;
    if(clip.top<0)clip.top=0;
    if(clip.right>(LONG)d->Width)clip.right=(LONG)d->Width;
    if(clip.bottom>(LONG)d->Height)clip.bottom=(LONG)d->Height;
    if(clip.left>=clip.right || clip.top>=clip.bottom)return;
    BOOLEAN swapRB=(s->Format==D3DDDIFMT_A8B8G8R8 && IsBgraFormat(d->Format)) ||
                   (IsBgraFormat(s->Format) && d->Format==D3DDDIFMT_A8B8G8R8);
    BOOLEAN forceOpaque=(d->Format==D3DDDIFMT_X8R8G8B8);
    BOOLEAN oneToOne=(sw==dw && sh==dh);
    if(oneToOne) {
        LONG ox=srcR.left-dstR.left,oy=srcR.top-dstR.top;
        if(clip.left+ox<0)clip.left=-ox;
        if(clip.top+oy<0)clip.top=-oy;
        if(clip.right+ox>(LONG)s->Width)clip.right=(LONG)s->Width-ox;
        if(clip.bottom+oy>(LONG)s->Height)clip.bottom=(LONG)s->Height-oy;
        if(clip.left>=clip.right || clip.top>=clip.bottom)return;
        ULONG copyW=(ULONG)(clip.right-clip.left);
        ULONG copyH=(ULONG)(clip.bottom-clip.top);
        BOOLEAN reverseY=sameAlloc && oy<0;
        for(ULONG row=0;row<copyH;row++) {
            ULONG dy=(ULONG)(reverseY?(clip.bottom-1-(LONG)row):(clip.top+(LONG)row));
            ULONG sy=(ULONG)((LONG)dy+oy);
            SIZE_T sOff=(SIZE_T)sy*s->Pitch+(SIZE_T)(clip.left+ox)*s->Bpp;
            SIZE_T dOff=(SIZE_T)dy*d->Pitch+(SIZE_T)clip.left*d->Bpp;
            SIZE_T rowBytes=(SIZE_T)copyW*d->Bpp;
            if(sOff+rowBytes>s->Size || dOff+rowBytes>d->Size)continue;
            if(!swapRB && !forceOpaque && s->Bpp==d->Bpp) {
                RtlMoveMemory(d->Cpu+dOff,s->Cpu+sOff,rowBytes);
            } else if(s->Bpp==4 && d->Bpp==4) {
                static ULONG s_bltSrc[4096];
                static ULONG s_bltDst[4096];
                if(!sameAlloc && copyW<=4096) {
                    const ULONG *sp=(const ULONG *)(s->Cpu+sOff);
                    if(!s->Cached) {
                        RtlCopyMemory(s_bltSrc,sp,rowBytes);
                        sp=s_bltSrc;
                    }
                    const ULONGLONG *sp64=(const ULONGLONG *)sp;
                    ULONGLONG *dp64=(ULONGLONG *)s_bltDst;
                    ULONG pairs=copyW/2;
                    for(ULONG k=0;k<pairs;k++) {
                        ULONGLONG p2=sp64[k];
                        if(swapRB)p2=(p2&0xFF00FF00FF00FF00ULL)|((p2&0x00FF000000FF0000ULL)>>16)|((p2&0x000000FF000000FFULL)<<16);
                        if(forceOpaque)p2|=0xFF000000FF000000ULL;
                        dp64[k]=p2;
                    }
                    if(copyW&1) {
                        ULONG px=sp[copyW-1];
                        if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
                        if(forceOpaque)px|=0xFF000000u;
                        s_bltDst[copyW-1]=px;
                    }
                    RtlCopyMemory(d->Cpu+dOff,s_bltDst,rowBytes);
                } else {
                    const ULONG *sp=(const ULONG *)(s->Cpu+sOff);
                    ULONG *dp=(ULONG *)(d->Cpu+dOff);
                    for(ULONG x=0;x<copyW;x++) {
                        ULONG px=sp[x];
                        if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
                        if(forceOpaque)px|=0xFF000000u;
                        dp[x]=px;
                    }
                }
            }
        }
        return;
    }
    /* 缩放 Blt（32bpp）：先整行拷贝至 L1 缓存再水平采样，避免逐像素读 WriteCombined */
    if(s->Bpp!=4 || d->Bpp!=4)return;
    static ULONG s_scSrc[4096];
    static ULONG s_scDst[4096];
    ULONG outW=(ULONG)(clip.right-clip.left);
    BOOLEAN useLineBuf=(s->Width<=4096 && outW<=4096);
    LONG prevSy=-1;
    for(LONG dy=clip.top;dy<clip.bottom;dy++) {
        LONG sy=srcR.top+(LONG)(((LONGLONG)(dy-dstR.top)*sh)/dh);
        if(sy<0)sy=0;else if(sy>=(LONG)s->Height)sy=(LONG)s->Height-1;
        SIZE_T sRowOff=(SIZE_T)sy*s->Pitch;
        SIZE_T dRowOff=(SIZE_T)dy*d->Pitch;
        if(sRowOff+(SIZE_T)s->Width*4>s->Size || dRowOff+(SIZE_T)d->Width*4>d->Size)continue;
        if(useLineBuf) {
            if(sy!=prevSy) {
                const ULONG *sp=(const ULONG *)(s->Cpu+sRowOff);
                if(!s->Cached) {
                    RtlCopyMemory(s_scSrc,sp,(SIZE_T)s->Width*4u);
                    sp=s_scSrc;
                }
                for(ULONG i=0;i<outW;i++) {
                    LONG dx=clip.left+(LONG)i;
                    LONG sx=srcR.left+(LONG)(((LONGLONG)(dx-dstR.left)*sw)/dw);
                    if(sx<0)sx=0;else if(sx>=(LONG)s->Width)sx=(LONG)s->Width-1;
                    ULONG px=sp[sx];
                    if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
                    if(forceOpaque)px|=0xFF000000u;
                    s_scDst[i]=px;
                }
                prevSy=sy;
            }
            RtlCopyMemory(d->Cpu+dRowOff+(SIZE_T)clip.left*4u,s_scDst,(SIZE_T)outW*4u);
        } else {
            const ULONG *sp=(const ULONG *)(s->Cpu+sRowOff);
            ULONG *dp=(ULONG *)(d->Cpu+dRowOff);
            for(LONG dx=clip.left;dx<clip.right;dx++) {
                LONG sx=srcR.left+(LONG)(((LONGLONG)(dx-dstR.left)*sw)/dw);
                if(sx<0)sx=0;else if(sx>=(LONG)s->Width)sx=(LONG)s->Width-1;
                ULONG px=sp[sx];
                if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
                if(forceOpaque)px|=0xFF000000u;
                dp[dx]=px;
            }
        }
    }
}

static BOOLEAN SubmitGpuCopy(A830_ADAPTER *a,
    ULONGLONG srcGpu,ULONGLONG srcRem,ULONG srcPitch,
    ULONGLONG dstGpu,ULONGLONG dstRem,ULONG dstPitch,
    ULONG copyW,ULONG copyH) {
    if(!copyW || !copyH || !a->Memory.Commands.Cpu || !a->Hardware.Online)return FALSE;
    const ULONG maxRows=(A830_COMMAND_BYTES/4u-16u)/6u;
    ULONG y=0;
    while(y<copyH) {
        ULONG batchH=copyH-y;
        if(srcPitch!=dstPitch && batchH>maxRows)batchH=maxRows;
        ULONGLONG sStep=(ULONGLONG)y*srcPitch;
        ULONGLONG dStep=(ULONGLONG)y*dstPitch;
        if(sStep>=srcRem || dStep>=dstRem)return FALSE;
        ULONG words=A830BuildGpuCopy((unsigned *)a->Memory.Commands.Cpu,A830_COMMAND_BYTES/4u,
            srcGpu+sStep,srcRem-sStep,srcPitch,
            dstGpu+dStep,dstRem-dStep,dstPitch,copyW,batchH);
        if(!words)return FALSE;
        KeMemoryBarrier();
        NTSTATUS gpuSt;
        if(a->BridgeAttached) {
            GPU_COMMAND cmd={&a->Memory.Commands,0,words};
            gpuSt=A830BridgeExecute(&cmd,1);
        } else {
            gpuSt=GpuSubmit(&a->Hardware,&a->Memory.Commands,0,words);
            if(NT_SUCCESS(gpuSt))gpuSt=GpuWait(&a->Hardware,a->Hardware.Submitted,10000000);
        }
        if(!NT_SUCCESS(gpuSt))return FALSE;
        y+=batchH;
    }
    return TRUE;
}

static BOOLEAN ClipRect1to1(const A830_SURFACE_VIEW *s,const A830_SURFACE_VIEW *d,
    RECT srcR,RECT dstR,RECT *clip,LONG *outOx,LONG *outOy) {
    if(clip->left<dstR.left)clip->left=dstR.left;
    if(clip->top<dstR.top)clip->top=dstR.top;
    if(clip->right>dstR.right)clip->right=dstR.right;
    if(clip->bottom>dstR.bottom)clip->bottom=dstR.bottom;
    if(clip->left<0)clip->left=0;
    if(clip->top<0)clip->top=0;
    if(clip->right>(LONG)d->Width)clip->right=(LONG)d->Width;
    if(clip->bottom>(LONG)d->Height)clip->bottom=(LONG)d->Height;
    LONG ox=srcR.left-dstR.left,oy=srcR.top-dstR.top;
    if(clip->left+ox<0)clip->left=-ox;
    if(clip->top+oy<0)clip->top=-oy;
    if(clip->right+ox>(LONG)s->Width)clip->right=(LONG)s->Width-ox;
    if(clip->bottom+oy>(LONG)s->Height)clip->bottom=(LONG)s->Height-oy;
    *outOx=ox;*outOy=oy;
    return clip->left<clip->right && clip->top<clip->bottom;
}

static BOOLEAN BltRectViaStaging(A830_ADAPTER *a,const A830_SURFACE_VIEW *s,const A830_SURFACE_VIEW *d,
    RECT srcR,RECT dstR,RECT clip) {
    LONG sw=srcR.right-srcR.left,sh=srcR.bottom-srcR.top;
    LONG dw=dstR.right-dstR.left,dh=dstR.bottom-dstR.top;
    if(sw<=0 || sh<=0 || dw<=0 || dh<=0)return TRUE;
    if(sw==dw && sh==dh) {
        LONG ox=0,oy=0;
        if(!ClipRect1to1(s,d,srcR,dstR,&clip,&ox,&oy))return TRUE;
        ULONG copyW=(ULONG)(clip.right-clip.left);
        ULONG copyH=(ULONG)(clip.bottom-clip.top);
        ULONG packPitch=(copyW*4u+63u)&~63u;
        if(!packPitch || packPitch>a->Memory.PresentStaging.Size)return FALSE;
        ULONG stripMax=(ULONG)(a->Memory.PresentStaging.Size/packPitch);
        if(!stripMax)return FALSE;
        for(ULONG y=0;y<copyH;) {
            ULONG stripH=copyH-y;
            if(stripH>stripMax)stripH=stripMax;
            ULONGLONG sOff=(ULONGLONG)(clip.top+oy+(LONG)y)*s->Pitch+(ULONGLONG)(clip.left+ox)*4u;
            if(sOff>=s->Size)return FALSE;
            if(!SubmitGpuCopy(a,s->GpuAddr+sOff,s->Size-sOff,s->Pitch,
                a->Memory.PresentStaging.Address,a->Memory.PresentStaging.Size,packPitch,copyW,stripH))
                return FALSE;
            KeMemoryBarrier();
            A830_SURFACE_VIEW staged={0};
            staged.Cpu=a->Memory.PresentStaging.Cpu;
            staged.GpuAddr=a->Memory.PresentStaging.Address;
            staged.Size=(SIZE_T)stripH*packPitch;
            staged.Width=copyW;staged.Height=stripH;staged.Pitch=packPitch;
            staged.Format=s->Format;staged.Bpp=4;staged.Cached=TRUE;
            RECT stSrc={0,0,(LONG)copyW,(LONG)stripH};
            RECT stDst={clip.left,clip.top+(LONG)y,clip.right,clip.top+(LONG)(y+stripH)};
            BltRectCpu(&staged,d,stSrc,stDst,stDst,FALSE);
            y+=stripH;
        }
        return TRUE;
    }
    /* 缩放路径：先用 GPU 把裁剪所需的源区域分条带拉到 Cached Staging，再由 CPU 从 L1 缓存缩放写入 */
    if(clip.left<dstR.left)clip.left=dstR.left;
    if(clip.top<dstR.top)clip.top=dstR.top;
    if(clip.right>dstR.right)clip.right=dstR.right;
    if(clip.bottom>dstR.bottom)clip.bottom=dstR.bottom;
    if(clip.left<0)clip.left=0;if(clip.top<0)clip.top=0;
    if(clip.right>(LONG)d->Width)clip.right=(LONG)d->Width;
    if(clip.bottom>(LONG)d->Height)clip.bottom=(LONG)d->Height;
    if(clip.left>=clip.right || clip.top>=clip.bottom)return TRUE;
    LONG sx0=srcR.left<0?0:srcR.left;
    LONG sx1=srcR.right>(LONG)s->Width?(LONG)s->Width:srcR.right;
    if(sx0>=sx1)return TRUE;
    ULONG packW=(ULONG)(sx1-sx0);
    ULONG packPitch=(packW*4u+63u)&~63u;
    if(!packPitch || packPitch>a->Memory.PresentStaging.Size)return FALSE;
    ULONG stripMax=(ULONG)(a->Memory.PresentStaging.Size/packPitch);
    if(!stripMax)return FALSE;
    BOOLEAN swapRB=(s->Format==D3DDDIFMT_A8B8G8R8 && IsBgraFormat(d->Format)) ||
                   (IsBgraFormat(s->Format) && d->Format==D3DDDIFMT_A8B8G8R8);
    BOOLEAN forceOpaque=(d->Format==D3DDDIFMT_X8R8G8B8);
    LONG syBase=-1,syEnd=-1;
    for(LONG dy=clip.top;dy<clip.bottom;dy++) {
        LONG sy=srcR.top+(LONG)(((LONGLONG)(dy-dstR.top)*sh)/dh);
        if(sy<0)sy=0;else if(sy>=(LONG)s->Height)sy=(LONG)s->Height-1;
        if(sy<syBase || sy>=syEnd) {
            LONG needEnd=srcR.top+(LONG)(((LONGLONG)(clip.bottom-1-dstR.top)*sh)/dh)+1;
            if(needEnd<sy+1)needEnd=sy+1;
            if(needEnd>(LONG)s->Height)needEnd=(LONG)s->Height;
            ULONG stripH=(ULONG)(needEnd-sy);
            if(stripH>stripMax)stripH=stripMax;
            ULONGLONG sOff=(ULONGLONG)sy*s->Pitch+(ULONGLONG)sx0*4u;
            if(sOff>=s->Size)return FALSE;
            if(!SubmitGpuCopy(a,s->GpuAddr+sOff,s->Size-sOff,s->Pitch,
                a->Memory.PresentStaging.Address,a->Memory.PresentStaging.Size,packPitch,packW,stripH))
                return FALSE;
            KeMemoryBarrier();
            syBase=sy;syEnd=sy+(LONG)stripH;
        }
        SIZE_T dRowOff=(SIZE_T)dy*d->Pitch;
        if(dRowOff+(SIZE_T)d->Width*4>d->Size)continue;
        const ULONG *sp=(const ULONG *)(a->Memory.PresentStaging.Cpu+(SIZE_T)(sy-syBase)*packPitch);
        ULONG *dp=(ULONG *)(d->Cpu+dRowOff);
        for(LONG dx=clip.left;dx<clip.right;dx++) {
            LONG sx=srcR.left+(LONG)(((LONGLONG)(dx-dstR.left)*sw)/dw);
            if(sx<sx0)sx=sx0;else if(sx>=sx1)sx=sx1-1;
            ULONG px=sp[sx-sx0];
            if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
            if(forceOpaque)px|=0xFF000000u;
            dp[dx]=px;
        }
    }
    return TRUE;
}

static NTSTATUS ExecutePresent(A830_ADAPTER *a,const A830_DMA *dma) {
    A830_SURFACE_VIEW srcView={0},dstView={0};
    NTSTATUS st=ResolveAllocSurface(a,dma->Destination,dma->DstSegment,dma->DstPhysical,&dstView);
    if(!NT_SUCCESS(st))return STATUS_SUCCESS; /* 无法映射的表面安全跳过，不触发 TDR */
    if(dma->Operation==13) {
        /* Present ColorFill */
        ULONG rectCount=dma->SubRectCount?dma->SubRectCount:1;
        for(ULONG i=0;i<rectCount;i++) {
            RECT r=dma->SubRectCount?dma->SubRects[i]:dma->DstRect;
            if(r.left<dma->DstRect.left)r.left=dma->DstRect.left;
            if(r.top<dma->DstRect.top)r.top=dma->DstRect.top;
            if(r.right>dma->DstRect.right)r.right=dma->DstRect.right;
            if(r.bottom>dma->DstRect.bottom)r.bottom=dma->DstRect.bottom;
            if(r.left<0)r.left=0;if(r.top<0)r.top=0;
            if(r.right>(LONG)dstView.Width)r.right=(LONG)dstView.Width;
            if(r.bottom>(LONG)dstView.Height)r.bottom=(LONG)dstView.Height;
            if(r.left>=r.right || r.top>=r.bottom || dstView.Bpp!=4)continue;
            ULONG rowBytes=(ULONG)(r.right-r.left)*4u;
            for(LONG y=r.top;y<r.bottom;y++) {
                SIZE_T off=(SIZE_T)y*dstView.Pitch+(SIZE_T)r.left*4u;
                if(off+rowBytes<=dstView.Size)RtlFillMemoryUlong(dstView.Cpu+off,rowBytes,dma->Value);
            }
        }
        KeMemoryBarrier();
        if(dstView.Cached && dstView.Mdl)KeFlushIoBuffers(dstView.Mdl,FALSE,TRUE);
        ReleaseSurfaceView(&dstView);
        return STATUS_SUCCESS;
    }
    st=ResolveAllocSurface(a,dma->Source,dma->SrcSegment,dma->SrcPhysical,&srcView);
    if(!NT_SUCCESS(st)){ReleaseSurfaceView(&dstView);return STATUS_SUCCESS;}
    RECT srcR=dma->SrcRect,dstR=dma->DstRect;
    if(srcR.right<=srcR.left || srcR.bottom<=srcR.top) {
        srcR.left=0;srcR.top=0;srcR.right=(LONG)srcView.Width;srcR.bottom=(LONG)srcView.Height;
    }
    if(dstR.right<=dstR.left || dstR.bottom<=dstR.top) {
        dstR.left=0;dstR.top=0;dstR.right=(LONG)dstView.Width;dstR.bottom=(LONG)dstView.Height;
    }
    BOOLEAN sameAlloc=(dma->Source==dma->Destination);
    /* UMD 已按 D3D11 规范对 B8G8R8X8 采样设置 VK_COMPONENT_SWIZZLE_ONE，且 DPU 硬件扫描忽略 X 通道，
       因此 A8R8G8B8 -> X8R8G8B8 无需 CPU 强写 alpha，可直接走 0% CPU 的 Adreno 硬件 CP_MEMCPY */
    BOOLEAN sameOrder=(srcView.Format==dstView.Format) || (IsBgraFormat(srcView.Format) && IsBgraFormat(dstView.Format));
    ULONG rectCount=dma->SubRectCount?dma->SubRectCount:1;
    /* Adreno 830 SQE 的 CP_MEMCPY (0x75) 在大块拷贝/特定偏移下会卡死 CP 微码触发连环 TDR；
       Present Blt 仅在旧式 GDI/重定向路径触发（常规 DWM 走 MPO3 DirectFlip 零拷贝），
       直接走已优化的 L1 行缓冲 BltRectCpu 通道，彻底杜绝任何 CP_MEMCPY 挂死风险。 */
    UNREFERENCED_PARAMETER(sameOrder);
    UNREFERENCED_PARAMETER(rectCount);
    /* 兜底通用 CPU Blt 通道（GPU 离线或源已在 Cached 内存时） */
    if(srcView.Cached && srcView.Mdl)KeFlushIoBuffers(srcView.Mdl,TRUE,TRUE);
    if(dma->SubRectCount) {
        for(ULONG i=0;i<dma->SubRectCount;i++)BltRectCpu(&srcView,&dstView,srcR,dstR,dma->SubRects[i],sameAlloc);
    } else {
        BltRectCpu(&srcView,&dstView,srcR,dstR,dstR,sameAlloc);
    }
    KeMemoryBarrier();
    if(dstView.Cached && dstView.Mdl)KeFlushIoBuffers(dstView.Mdl,FALSE,TRUE);
    ReleaseSurfaceView(&srcView);
    ReleaseSurfaceView(&dstView);
    return STATUS_SUCCESS;
}

static NTSTATUS Execute(A830_ADAPTER *a,A830_DMA *dma) {
    if(dma->Operation==12 || dma->Operation==13)return ExecutePresent(a,dma);
    if(dma->Operation>=9 && dma->Operation<=11) {
        NTSTATUS status=A830ResolvePaging(a,dma);if(!NT_SUCCESS(status))return status;
    }
    if(dma->Operation==0)return STATUS_SUCCESS;
    if(dma->Operation==8) {
        if(!dma->Destination || ((ULONG_PTR)dma->Destination&7))return STATUS_INVALID_PARAMETER;
        InterlockedExchange64((volatile LONG64 *)dma->Destination,(LONG64)dma->FenceValue);return STATUS_SUCCESS;
    }
    if(dma->Operation==2 || dma->Operation==3) {
        if(dma->Operation==2)RtlFillMemoryUlong(dma->Destination,dma->Bytes,dma->Value);
        else RtlMoveMemory(dma->Destination,dma->Source,dma->Bytes);
        KeMemoryBarrier();return STATUS_SUCCESS;
    }
    if(dma->Operation!=1 || !dma->Bytes || dma->Bytes>4096 || ((dma->Offset|dma->Bytes)&3) ||
        dma->Offset>A830_SEGMENT_BYTES || dma->Bytes>A830_SEGMENT_BYTES-dma->Offset)return STATUS_INVALID_PARAMETER;
    PULONG commands=(PULONG)a->Memory.Commands.Cpu;
    ULONG count=dma->Bytes/4+2,parity=count;parity^=parity>>8;parity^=parity>>4;parity^=parity>>2;parity^=parity>>1;
    commands[0]=0x703D0000|count|((~parity&1)<<15);
    ULONGLONG address=A830_SEGMENT_ADDRESS+dma->Offset;commands[1]=(ULONG)address;commands[2]=(ULONG)(address>>32);
    for(ULONG i=0;i<dma->Bytes/4;i++)commands[i+3]=dma->Value;
    if(a->BridgeAttached) {
        GPU_COMMAND command={&a->Memory.Commands,0,count+1};
        NTSTATUS status=A830BridgeExecute(&command,1);
        return status;
    }
    NTSTATUS status=GpuSubmit(&a->Hardware,&a->Memory.Commands,0,count+1);
    if(NT_SUCCESS(status))status=GpuWait(&a->Hardware,a->Hardware.Submitted,10000000);
    return status;
}
A830_JOB *A830TakePending(A830_ADAPTER *a) {
    /* A prior render/display failure is not a failure of the next system
       paging packet. Keep that packet queued for reset; never manufacture
       DMA_PAGE_FAULTED for a CPU transfer we have not even executed. */
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    PLIST_ENTRY entry=(!a->Stopping && !a->Failed && !IsListEmpty(&a->Pending))?RemoveHeadList(&a->Pending):NULL;
    KeReleaseSpinLock(&a->QueueLock,old);
    return entry?CONTAINING_RECORD(entry,A830_JOB,Entry):NULL;
}
/* CPU 回退模式的 vsync 节拍：固定相位网格推进，不在 now 上累加，避免唤醒抖动
   永久累积成频率漂移；同时把丢拍合并成一次补发，并把上限钉死在
   MAX_VSYNC_CATCHUP 以内防止断点恢复后中断风暴。 */
#define MAX_VSYNC_CATCHUP 4ULL
static ULONGLONG VsyncPeriod(A830_ADAPTER *a) {
    ULONG rate=A830RefreshRate(a);if(!rate)rate=119;
    return (10000000ULL+rate/2)/rate;
}
/* Serialize with FreezeAtInterrupt. A DPC can already be pending, which
   does not invalidate the interrupt notification. */
static BOOLEAN NotifySharedFault(PVOID context) {
    A830_ADAPTER *a=context;
    if(ReadAcquire(&a->Stopping) || ReadAcquire(&a->Resetting))return FALSE;
    (VOID)Notify(a);
    return TRUE;
}
/* This is the same predicate for which ResetEngine must refuse a local
   reset. An IRQ queue head is not a reliable identifier of the offending
   packet on a shared VM. Request the appropriate recovery directly, once,
   even if the queue was empty or the packed node/fence happens to be zero. */
static BOOLEAN ReportSharedFault(A830_ADAPTER *a) {
    if(!ReadAcquire(&a->Failed))return FALSE;
    if(ReadAcquire(&a->Stopping) || ReadAcquire(&a->Resetting))return TRUE;
    LONG prior=ReadAcquire(&a->FaultReportState);
    if(prior)return prior>0;
    if(!A830NeedsAdapterRecovery(a))return FALSE;
    if(InterlockedCompareExchange(&a->FaultReportState,1,0))return TRUE;
    RtlZeroMemory(&a->Notify,sizeof(a->Notify));
    a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
    a->Notify.DmaPageFaulted.NodeOrdinal=0;
    a->Notify.DmaPageFaulted.FaultedPrimitiveAPISequenceNumber=MAXULONGLONG;
    a->Notify.DmaPageFaulted.FaultedPipelineStage=DXGK_RENDER_PIPELINE_STAGE_UNKNOWN;
    a->Notify.DmaPageFaulted.FaultedBindTableEntry=MAXULONG;
    a->Notify.DmaPageFaulted.PageFaultFlags=(DXGK_PAGE_FAULT_FLAGS)(
        DXGK_PAGE_FAULT_ADAPTER_RESET_REQUIRED|DXGK_PAGE_FAULT_FENCE_INVALID|
        ((a->Hardware.VmFaultSyn&(1u<<4))?DXGK_PAGE_FAULT_WRITE:0));
    a->Notify.DmaPageFaulted.FaultedVirtualAddress=a->Hardware.VmFaultFar;
    a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
    a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=a->Hardware.VmFaultFsr&0x7fffffffu;
    BOOLEAN sent=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,NotifySharedFault,a,0,&sent);
    if(!NT_SUCCESS(status) || !sent){
        /* Do not lose a pending, independently latched fence on failure. */
        InterlockedExchange(&a->FaultReportState,-1);
        return ReadAcquire(&a->Stopping) || ReadAcquire(&a->Resetting);
    }
    InterlockedExchange(&a->FaultReportState,2);
    InterlockedExchange64(&a->FaultFence,0);
    InterlockedExchange((volatile LONG *)&a->Hardware.HangCause,0);
    return TRUE;
}
VOID A830Worker(PVOID context) {
    A830_ADAPTER *a=context;
    PEX_TIMER inflightTimer=ExAllocateTimer(NULL,NULL,EX_TIMER_HIGH_RESOLUTION);
    ULONGLONG nextVsync=KeQueryInterruptTime();
    if(!A830DpuEnabled(a))nextVsync+=VsyncPeriod(a);
    for(;;) {
        if(ReadAcquire(&a->Stopping))break;
        LARGE_INTEGER timeout={0},*wait=NULL;
        BOOLEAN dpu=A830DpuEnabled(a);
        if(!dpu && a->VsyncEnabled) {
            ULONGLONG now=KeQueryInterruptTime();
            timeout.QuadPart=nextVsync>now?-(LONGLONG)(nextVsync-now):0;wait=&timeout;
        }
        ULONGLONG deadline=QcomGpuScanoutDeadline(a);
        if(deadline) {
            ULONGLONG now=KeQueryInterruptTime();LONGLONG due=deadline>now?-(LONGLONG)(deadline-now):0;
            if(!wait || due>timeout.QuadPart){timeout.QuadPart=due;wait=&timeout;}
        }
        /* 外接 DisplayPort Target 1 活跃时，将下一次外接 VSync 纳入唤醒截止时间，防止仅第二屏或扩展屏静态时 VSync 永久停摆 */
        BOOLEAN extActive=a->VsyncEnabled && ReadAcquire(&a->ExtPathActive) && A830DpuExtIsRunning(a);
        if(extActive && !a->Stopping && !a->Failed) {
            ULONGLONG now=KeQueryInterruptTime();
            ULONG extHz=A830DpuExtRefreshHz(a);
            ULONGLONG extPeriod=10000000ULL/(extHz?extHz:60u);
            if(!a->NextExtVsync)a->NextExtVsync=now+extPeriod;
            LONGLONG extDue=a->NextExtVsync>now?-(LONGLONG)(a->NextExtVsync-now):0;
            if(!wait || extDue>timeout.QuadPart){timeout.QuadPart=extDue;wait=&timeout;}
        }
        /* 若存在在途硬件任务或未消费 IRQ 记录：正常态启用 1ms 高分辨率兜底（硬中断正常到来即秒取消，零额外开销；偶发竞态丢中断 1ms 内自愈不掉帧）；连续漏硬中断切换 0.5ms；外接屏活跃也走高分辨率定时器确保 60/120Hz 节拍精准 */
        BOOLEAN hasInflight=FALSE;
        {
            KIRQL qOld;KeAcquireSpinLock(&a->QueueLock,&qOld);
            hasInflight=!IsListEmpty(&a->Inflight) || (a->IrqRead!=a->IrqWrite);
            KeReleaseSpinLock(&a->QueueLock,qOld);
        }
        BOOLEAN useHiRes=FALSE;
        if((hasInflight || extActive) && !a->Stopping && !a->Failed) {
            LONGLONG hiDue=0;
            if(hasInflight) {
                BOOLEAN degraded=ReadAcquire(&a->Hardware.IrqDegraded)!=0;
                hiDue=degraded?-5000LL:-10000LL; /* 降级态 0.5ms，正常态 1ms 高分辨率零合并兜底 */
            }
            if(extActive && wait && (!hasInflight || timeout.QuadPart>hiDue)) {
                hiDue=timeout.QuadPart?timeout.QuadPart:-1000LL;
            }
            if(inflightTimer && hiDue<0 && (!wait || hiDue>=timeout.QuadPart)) {
                EXT_SET_PARAMETERS tParams;ExInitializeSetTimerParameters(&tParams);tParams.NoWakeTolerance=0;
                ExSetTimer(inflightTimer,hiDue,0,&tParams);
                useHiRes=TRUE;
            } else if(hasInflight && (!wait || hiDue>timeout.QuadPart)) {
                timeout.QuadPart=hiDue;wait=&timeout;
            }
        }
        /* A contended optional cleanup retries even on a static desktop.
           Never replace the earlier display/IRQ deadline. */
        if(ReadAcquire(&a->BridgeBusy) && !a->Failed && !useHiRes &&
           (!wait || timeout.QuadPart < -160000LL)){
            timeout.QuadPart=-160000LL;wait=&timeout;
        }
        NTSTATUS waitStatus;
        if(useHiRes) {
            PVOID objs[2]={&a->Wake,inflightTimer};
            waitStatus=KeWaitForMultipleObjects(2,objs,WaitAny,Executive,KernelMode,FALSE,wait,NULL);
            if(waitStatus!=STATUS_WAIT_1)ExCancelTimer(inflightTimer,NULL);
            else waitStatus=STATUS_TIMEOUT;
        } else {
            waitStatus=KeWaitForSingleObject(&a->Wake,Executive,KernelMode,FALSE,wait);
        }
        if(ReadAcquire(&a->Stopping))break;
        if(a->VsyncEnabled)InterlockedIncrement64(&a->StatWakeCount);
        if(ReportSharedFault(a))goto display;
        ULONG prevIrqRead=a->IrqRead;
        RetireJobs(a,FALSE);
        if(waitStatus==STATUS_TIMEOUT && hasInflight && dpu && a->IrqRead!=prevIrqRead)
            InterlockedIncrement64(&a->StatIrqPollRescue);
        if(a->Stopping)break;
        /* #196 GPU 挂死快路径：RBBM 报 HANG_DETECT/CP_HW_ERROR 时精准定位队头罪魁任务并触发单引擎 TDR，避免干等 2 秒拖垮 DWM */
        ULONG hangCause=(ULONG)InterlockedExchange((volatile LONG *)&a->Hardware.HangCause,0);
        if(hangCause && !a->Failed && !IsListEmpty(&a->Inflight)) {
            KIRQL hOld;
            A830_JOB *culprit=NULL;
            KeAcquireSpinLock(&a->QueueLock,&hOld);
            if(!IsListEmpty(&a->Inflight)) {
                culprit=CONTAINING_RECORD(a->Inflight.Flink,A830_JOB,Entry);
            }
            KeReleaseSpinLock(&a->QueueLock,hOld);
            if(culprit) {
                if(culprit->Dma.Context && culprit->Dma.Context->CompletionBuffer.Cpu) {
                    InterlockedExchange((volatile LONG *)&((A830_COMPLETION *)culprit->Dma.Context->CompletionBuffer.Cpu)->Status,(LONG)STATUS_DEVICE_HUNG);
                }
                RtlZeroMemory(&a->Notify,sizeof(a->Notify));
                a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
                a->Notify.DmaPageFaulted.FaultedFenceId=culprit->Fence;
                a->Notify.DmaPageFaulted.NodeOrdinal=culprit->Node;
                a->Notify.DmaPageFaulted.PageFaultFlags=DXGK_PAGE_FAULT_ENGINE_RESET_REQUIRED;
                a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
                a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=hangCause&0x7fffffffu;
                Signal(a);
            }
        }
        LONG64 fault=InterlockedExchange64(&a->FaultFence,0);
        if(fault) {
            if(ReportSharedFault(a))goto display;
            RtlZeroMemory(&a->Notify,sizeof(a->Notify));a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
            a->Notify.DmaPageFaulted.FaultedFenceId=(ULONG)fault;
            a->Notify.DmaPageFaulted.NodeOrdinal=(ULONG)((ULONGLONG)fault>>32);
            a->Notify.DmaPageFaulted.PageFaultFlags=DXGK_PAGE_FAULT_ENGINE_RESET_REQUIRED;
            a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
            a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=(ULONG)a->Failed&0x7fffffffu;Signal(a);
        }
display:
        if(a->Stopping)break;
        A830DpuWork(a);
        if(a->Stopping)break;
        if(!a->Failed) {
            BOOLEAN busy=!A830BridgeCollectShared();
            if(busy!=(BOOLEAN)ReadAcquire(&a->BridgeBusy))InterlockedExchange(&a->BridgeBusy,busy);
        }
        if(a->Stopping)break;
        ULONGLONG now=KeQueryInterruptTime();BOOLEAN tick=!dpu && a->VsyncEnabled && now>=nextVsync;
        if(tick){
            ULONGLONG period=VsyncPeriod(a);
            ULONGLONG missed=(now-nextVsync)/period+1;
            if(missed>MAX_VSYNC_CATCHUP)nextVsync=now+period;   /* 相位重对齐 */
            else nextVsync+=missed*period;                       /* 网格推进 */
            InterlockedIncrement64(&a->StatTickCount);
        }
        /* 外接 DisplayPort Target 1 独立 VSync 通知节奏 */
        if(a->VsyncEnabled && ReadAcquire(&a->ExtPathActive) && A830DpuExtIsRunning(a)) {
            ULONG extHz=A830DpuExtRefreshHz(a);
            ULONGLONG extPeriod=10000000ULL/(extHz?extHz:60u);
            if(!a->NextExtVsync || now>=a->NextExtVsync) {
                a->NextExtVsync=(!a->NextExtVsync || (now-a->NextExtVsync)>extPeriod*4ULL)?(now+extPeriod):(a->NextExtVsync+extPeriod);
                BOOLEAN extRes=FALSE;
                (VOID)a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830NotifyExtVsync,a,0,&extRes);
            }
        } else {
            a->NextExtVsync=0;
        }
        if(QcomGpuScanoutEnabled(a))QcomGpuScanoutPump(a);
        if(tick) {
            if(!a->ScanoutPitch)InterlockedIncrement64(&a->StatNotifySuppressed);
            else {
                BOOLEAN result=FALSE;
                NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830NotifyVsync,a,0,&result);
                if(!NT_SUCCESS(status))A830SetFailure(a,status);
                else InterlockedIncrement64(&a->StatNotifyCount);
            }
        }
        InterlockedExchange(&a->WorkerBusy,1);
        for(;;) {
            if(a->Failed || a->Stopping)break;
            if(a->PreemptPending && !IsListEmpty(&a->Inflight))break;
            ULONG node,preemption;
            while(TakePreemption(a,&node,&preemption)) {
                RtlZeroMemory(&a->Notify,sizeof(a->Notify));a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PREEMPTED;
                a->Notify.DmaPreempted.PreemptionFenceId=preemption;a->Notify.DmaPreempted.LastCompletedFenceId=a->Completed[node];
                a->Notify.DmaPreempted.NodeOrdinal=node;
                Signal(a);
            }
            if(QcomGpuScanoutEnabled(a) && QcomGpuScanoutPump(a))break;
            A830_JOB *job=A830TakePending(a);if(!job)break;
            PLIST_ENTRY entry=&job->Entry;
            if(a->Failed || a->Stopping){ExInterlockedInsertHeadList(&a->Pending,entry,&a->QueueLock);break;}
            /* CPU paging jobs form a global ordering barrier. Never run
               them before earlier GPU work, and never issue later work across one. */
            if(!IsListEmpty(&a->Inflight) && job->Dma.Operation!=5) {
                ExInterlockedInsertHeadList(&a->Pending,entry,&a->QueueLock);break;
            }
            NTSTATUS status;
            if(HardwareJob(&job->Dma)) {
                if(ReadAcquire(&a->Hardware.HostRailsIdle)!=0)GpuHostRailsSet(&a->Hardware,0);
                KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
                status=IssueJob(a,job,NULL);
                if(NT_SUCCESS(status))InsertTailList(&a->Inflight,entry);
                else if(status==STATUS_DEVICE_BUSY)InsertHeadList(&a->Pending,entry);
                KeReleaseSpinLock(&a->QueueLock,old);
                if(status==STATUS_DEVICE_BUSY)break;
                if(NT_SUCCESS(status))continue;
            } else status=Execute(a,&job->Dma);
            if(!NT_SUCCESS(status)) {

                A830SetFailure(a,status);RtlZeroMemory(&a->Notify,sizeof(a->Notify));
                a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
                a->Notify.DmaPageFaulted.FaultedFenceId=job->Fence;
                a->Notify.DmaPageFaulted.NodeOrdinal=job->Node;
                a->Notify.DmaPageFaulted.FaultedPrimitiveAPISequenceNumber=MAXULONGLONG;
                a->Notify.DmaPageFaulted.FaultedPipelineStage=DXGK_RENDER_PIPELINE_STAGE_UNKNOWN;
                a->Notify.DmaPageFaulted.FaultedBindTableEntry=MAXULONG;
                a->Notify.DmaPageFaulted.PageFaultFlags=DXGK_PAGE_FAULT_ENGINE_RESET_REQUIRED;
                a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
                a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=(ULONG)status&0x7fffffffu;
                Signal(a);
                A830FinishJob(job,TRUE);
                A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));break;
            }

            A830PublishFence(&a->Completed[job->Node],job->Fence);RtlZeroMemory(&a->Notify,sizeof(a->Notify));
            a->Notify.InterruptType=DXGK_INTERRUPT_DMA_COMPLETED;a->Notify.DmaCompleted.SubmissionFenceId=job->Fence;
            a->Notify.DmaCompleted.NodeOrdinal=job->Node;
            Signal(a);
            A830FinishJob(job,TRUE);
            A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));
            if(a->Stopping || a->Failed)break;
            if(!dpu && a->VsyncEnabled && KeQueryInterruptTime()>=nextVsync)break;
        }
        InterlockedExchange(&a->WorkerBusy,0);
    }
    if(inflightTimer)ExDeleteTimer(inflightTimer,TRUE,TRUE,NULL);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
