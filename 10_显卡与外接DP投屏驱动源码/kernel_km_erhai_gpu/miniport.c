#include "adapter.h"
#include "../regs.h"

static BOOLEAN Barrier(PVOID context){UNREFERENCED_PARAMETER(context);return TRUE;}
static VOID Synchronize(PVOID context) {
    A830_ADAPTER *a=context;BOOLEAN result;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,Barrier,a,0,&result);
    if(!NT_SUCCESS(status))A830SetFailure(a,status);
}
static VOID DisplayWake(PKDPC dpc,PVOID context,PVOID first,PVOID second) {
    UNREFERENCED_PARAMETER(dpc);UNREFERENCED_PARAMETER(first);UNREFERENCED_PARAMETER(second);
    A830_ADAPTER *a=context;KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
}
static VOID RegisterHardwareInfo(PDEVICE_OBJECT device) {
    HANDLE key;
    if(!NT_SUCCESS(IoOpenDeviceRegistryKey(device,PLUGPLAY_REGKEY_DRIVER,KEY_SET_VALUE,&key)))return;
    static const struct {PCWSTR Name,Value;} strings[]={
        {L"HardwareInformation.AdapterString",L"Qualcomm Adreno 830"},
        {L"HardwareInformation.ChipType",L"Qualcomm Adreno 830"},
        {L"HardwareInformation.DacType",L"Internal"},
        {L"HardwareInformation.BiosString",L"UEFI"}
    };
    UNICODE_STRING name,value;
    for(ULONG i=0;i<RTL_NUMBER_OF(strings);i++) {
        RtlInitUnicodeString(&name,strings[i].Name);RtlInitUnicodeString(&value,strings[i].Value);
        ZwSetValueKey(key,&name,0,REG_SZ,value.Buffer,value.Length+sizeof(WCHAR));
    }
    ULONG bytes=A830_SEGMENT_BYTES;ULONGLONG wideBytes=bytes;
    RtlInitUnicodeString(&name,L"HardwareInformation.MemorySize");
    ZwSetValueKey(key,&name,0,REG_DWORD,&bytes,sizeof(bytes));
    RtlInitUnicodeString(&name,L"HardwareInformation.qwMemorySize");
    ZwSetValueKey(key,&name,0,REG_QWORD,&wideBytes,sizeof(wideBytes));
    ZwClose(key);
}
static NTSTATUS Add(PDEVICE_OBJECT device,PVOID *context) {
    A830_ADAPTER *a=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*a),GPU_TAG);
    if(!a)return STATUS_INSUFFICIENT_RESOURCES;
    a->BrightnessWork=IoAllocateWorkItem(device);
    if(!a->BrightnessWork){ExFreePoolWithTag(a,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
    KeInitializeEvent(&a->BrightnessIdle,NotificationEvent,TRUE);
    RegisterHardwareInfo(device);

    /* ExAllocatePool2 already zeroed the embedded GPU state. */
    a->Hardware.Synchronize=Synchronize;a->Hardware.Host=a;
    KeInitializeEvent(&a->Hardware.Event,SynchronizationEvent,FALSE);KeInitializeSpinLock(&a->Hardware.RingLock);
    KeInitializeMutex(&a->Hardware.MappingLock,0);KeInitializeMutex(&a->Hardware.PowerLock,0);
    KeInitializeSpinLock(&a->QueueLock);KeInitializeMutex(&a->DisplayPowerLock,0);KeInitializeMutex(&a->PagingLock,0);
    KeInitializeEvent(&a->Wake,SynchronizationEvent,FALSE);InitializeListHead(&a->Pending);InitializeListHead(&a->Free);InitializeListHead(&a->Inflight);InitializeListHead(&a->Contexts);KeInitializeSpinLock(&a->ContextLock);
    KeInitializeDpc(&a->DisplayWake,DisplayWake,a);
    KeInitializeSpinLock(&a->CompletionNotifyLock);
    KeInitializeEvent(&a->ResetDone,NotificationEvent,TRUE);
    for(ULONG i=0;i<A830_QUEUE_DEPTH;i++)InsertTailList(&a->Free,&a->Jobs[i].Entry);
    a->Brightness=50;a->PanelBrightness=695;
    {
        UNICODE_STRING cbName;
        OBJECT_ATTRIBUTES cbOa;
        RtlInitUnicodeString(&cbName,L"\\Callback\\ErhaiDisplayPower");
        InitializeObjectAttributes(&cbOa,&cbName,OBJ_CASE_INSENSITIVE|OBJ_PERMANENT,NULL,NULL);
        (VOID)ExCreateCallback(&a->DisplayPowerCb,&cbOa,TRUE,TRUE);
    }
    *context=a;return STATUS_SUCCESS;
}
static VOID StopWorker(A830_ADAPTER *a) {
    InterlockedIncrement(&a->Generation);A830SetFailure(a,STATUS_DEVICE_NOT_READY);
    InterlockedExchange(&a->Stopping,1);
    A830BrightnessStop(a);
    KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
        A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
        InterlockedExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED);InterlockedIncrement((volatile LONG *)&page->Generation);
        KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
    }
    KeReleaseSpinLock(&a->ContextLock,old);KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    InterlockedExchange(&a->ResetStage,3);
    if(a->Thread){ZwWaitForSingleObject(a->Thread,FALSE,NULL);ZwClose(a->Thread);a->Thread=NULL;}
    InterlockedExchange(&a->ResetStage,4);
    /* Hardware may still read pinned command BOs. Quiesce before dropping references. */
    {
       if(a->BridgeAttached)A830BridgeStopHardware(a);
        else if(a->Hardware.Online)GpuStop(&a->Hardware);
    }
    KeAcquireSpinLock(&a->QueueLock,&old);
    A830DrainCompletionNotifications(a,TRUE);
    KeReleaseSpinLock(&a->QueueLock,old);
    InterlockedExchange(&a->ResetStage,5);
    A830RetireStopped(a);
    PLIST_ENTRY entry;
    while((entry=ExInterlockedRemoveHeadList(&a->Pending,&a->QueueLock))) {
        A830FinishJob(CONTAINING_RECORD(entry,A830_JOB,Entry),TRUE);
        A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));
    }
}
static NTSTATUS StartWorker(A830_ADAPTER *a) {
    if(a->Thread)return STATUS_SUCCESS;
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,NULL,OBJ_KERNEL_HANDLE,NULL,NULL);
    InterlockedExchange(&a->FaultReportState,0);
    InterlockedExchange(&a->BridgeBusy,0);
    InterlockedExchange(&a->Stopping,0);
    return PsCreateSystemThread(&a->Thread,SYNCHRONIZE,&attributes,NULL,NULL,A830Worker,a);
}
NTSTATUS A830AdapterStop(PVOID context) {
    A830_ADAPTER *a=context;
    InterlockedExchange(&a->Stopping,1);
    A830DpStop(a);
    NTSTATUS video=A830BridgeCloseVideo();if(!NT_SUCCESS(video))return video;
    StopWorker(a);
    NTSTATUS display=A830DisplayRelease(a);
    if(NT_SUCCESS(display))display=A830DpuStop(a);
    if(!NT_SUCCESS(display))return display;
    NTSTATUS copied=QcomGpuScanoutStop(a);if(!NT_SUCCESS(copied))return copied;
    A830BridgeDetach(a);
    GpuStop(&a->Hardware);A830MemoryStop(a);
    NTSTATUS rails=GpuMultimediaPower(&a->Hardware,GPU_MULTIMEDIA_DISPLAY,FALSE);
    if(!NT_SUCCESS(rails))return rails;
    GpuUnbind(&a->Hardware);A830DisplayStop(a);return STATUS_SUCCESS;
}
static VOID WriteStartDiag(ULONG stage, NTSTATUS status, const A830_ADAPTER *a, ULONG regLen) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    ULONG d[8] = {
        stage, (ULONG)status,
        a ? a->DisplayInfo.Width : 0,
        a ? a->DisplayInfo.Height : 0,
        a ? a->DisplayInfo.Pitch : 0,
        a ? (ULONG)a->DisplayInfo.PhysicAddress.LowPart : 0,
        a ? (ULONG)a->DisplayInfo.ColorFormat : 0,
        regLen
    };
    UNICODE_STRING path; RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    OBJECT_ATTRIBUTES attr; InitializeObjectAttributes(&attr, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    HANDLE key = NULL;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &attr))) {
        UNICODE_STRING name; RtlInitUnicodeString(&name, L"ErhaiGpuStartDiag");
        ZwSetValueKey(key, &name, 0, REG_BINARY, d, sizeof(d));
        ZwClose(key);
    }
}
static NTSTATUS Start(PVOID context,PDXGK_START_INFO start,PDXGKRNL_INTERFACE dxgk,PULONG sources,PULONG children) {
    UNREFERENCED_PARAMETER(start);
    A830_ADAPTER *a=context;a->Dxgk=*dxgk;*sources=0;*children=0;
    A830SetFailure(a,0);

    NTSTATUS displayStatus=A830DisplayStart(a);
    if(!NT_SUCCESS(displayStatus)){WriteStartDiag(1,displayStatus,a,0);return displayStatus;}
    *sources=2;*children=2;
    InterlockedExchange(&a->PrimaryPathActive,1);
    InterlockedExchange(&a->PrimarySourceId,0);
    InterlockedExchange(&a->ExtPathActive,0);
    InterlockedExchange(&a->ExtSourceId,1);
    DXGK_DEVICE_INFO info={0};NTSTATUS status=dxgk->DxgkCbGetDeviceInformation(dxgk->DeviceHandle,&info);
    if(!NT_SUCCESS(status)){WriteStartDiag(2,status,a,0);A830DisplayStop(a);return status;}
    PHYSICAL_ADDRESS registers={0};ULONG length=0;
    for(ULONG list=0;list<info.TranslatedResourceList->Count;list++) {
        PCM_PARTIAL_RESOURCE_LIST resources=&info.TranslatedResourceList->List[list].PartialResourceList;
        for(ULONG i=0;i<resources->Count;i++) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR r=resources->PartialDescriptors+i;
            if(r->Type==CmResourceTypeMemory && r->u.Memory.Start.QuadPart==0x03D00000){registers=r->u.Memory.Start;length=r->u.Memory.Length;}
        }
    }

    a->GpuRegisters=registers;a->GpuRegisterSize=length;

    ULONG failStage=3;
    status=GpuBind(&a->Hardware,registers,length);
    if(NT_SUCCESS(status)){failStage=4;status=GpuMultimediaPower(&a->Hardware,GPU_MULTIMEDIA_DISPLAY,TRUE);}
    if(NT_SUCCESS(status)){failStage=5;status=GpuStart(&a->Hardware);}
    if(NT_SUCCESS(status)){failStage=6;status=A830MemoryStart(a);}
    /* 提升内核定时器精度到 0.5ms：119Hz/120Hz 需要 8.3ms 级唤醒，提前生效以便
       DPU 初始化自检与高分辨率 VSync 定时器获得亚毫秒精度。 */
    a->TimerResActual=ExSetTimerResolution(5000,TRUE);
    if(NT_SUCCESS(status)) {
        /* GPU scanout must be available before enabling display submission.
           DPU initialization may retain that GPU-only scanout path. A failure
           here is non-fatal: the CPU copy fallback stays active. */
        failStage=7;
        status=QcomGpuScanoutStart(a);
        if(NT_SUCCESS(status)) {
            NTSTATUS dpu=A830DpuInitialize(a);
            DpuDiagFlush(dpu);
            A830ScanoutPopulateSlots(a,!A830DpuEnabled(a));
            if(!A830DpuEnabled(a))QcomGpuScanoutStartCpu(a);
        }
    }
    if(NT_SUCCESS(status)){failStage=8;status=StartWorker(a);}
    if(NT_SUCCESS(status)){failStage=9;A830BridgeAttach(a);(VOID)A830DpStart(a);}
    WriteStartDiag(NT_SUCCESS(status)?10:failStage,status,a,length);
    if(!NT_SUCCESS(status))A830AdapterStop(a);

    return status;
}
static NTSTATUS Remove(PVOID context){
    A830_ADAPTER *a=context;
    if(a->Hardware.Tsens || a->Hardware.ThermalEvents)GpuDetachThermal(&a->Hardware);
    KeRemoveQueueDpc(&a->DisplayWake);KeFlushQueuedDpcs();
    if(a->TimerResActual)ExSetTimerResolution(0,FALSE);
    if(a->DisplayPowerCb){ObDereferenceObject(a->DisplayPowerCb);a->DisplayPowerCb=NULL;}
    A830BridgeRemove();
    IoFreeWorkItem(a->BrightnessWork);
    ExFreePoolWithTag(a,GPU_TAG);return STATUS_SUCCESS;
}
static BOOLEAN Interrupt(PVOID context,ULONG message) {
    UNREFERENCED_PARAMETER(message);A830_ADAPTER *a=context;
    InterlockedIncrement64(&a->Hardware.StatIrqRawCalls);
    BOOLEAN handled=GpuInterrupt(&a->Hardware,0);
    if(!handled) {
        for(ULONG i=1;i<4+RTL_NUMBER_OF(a->Hardware.Vm);i++)if(GpuInterrupt(&a->Hardware,i))handled=TRUE;
    }
    if(handled) {
        InterlockedIncrement64(&a->StatIrqCount);
        InterlockedIncrement64(&a->Hardware.StatIrqHandled);
    }
    if(handled && a->Hardware.Fault && !A830CompareFailure(a,(LONG)a->Hardware.Fault,0)) {
        KeMemoryBarrier();
        if(a->IrqRead!=a->IrqWrite) {
            ULONG slot=a->IrqRead%RTL_NUMBER_OF(a->IrqRecords);
            InterlockedExchange64(&a->FaultFence,((LONG64)a->IrqRecords[slot].Node<<32)|a->IrqRecords[slot].Fence);
        }
    }
    if(handled) {
        if(A830InterruptComplete(a)) {
            InterlockedIncrement64(&a->Hardware.StatIrqDirectComplete);
            InterlockedExchange(&a->Hardware.IrqMissStreak,0);
            InterlockedExchange(&a->Hardware.IrqDegraded,0);
        } else {
            a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
        }
    }
    return handled;
}
static VOID Dpc(PVOID context) {
    A830_ADAPTER *a=context;GpuDpc(&a->Hardware);
    if(a->Hardware.Online && a->Hardware.Memory.Cpu && !a->Stopping && !a->Failed && a->IrqRead!=a->IrqWrite) {
        KeMemoryBarrier();
        ULONG slot=a->IrqRead%RTL_NUMBER_OF(a->IrqRecords);
        ULONGLONG completed=*(volatile ULONGLONG *)a->Hardware.Memory.Cpu;
        if(completed>=a->IrqRecords[slot].HardwareFence) {
            BOOLEAN result=FALSE;
            a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
        }
    }
    A830DrainCompletionNotifications(a,FALSE);
    LONG failed=ReadAcquire(&a->Failed);
    if(failed) {
        KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
        for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
            A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            if(!InterlockedCompareExchange((volatile LONG *)&page->Status,failed,0))
                InterlockedIncrement((volatile LONG *)&page->Generation);
            if(c->Completion)KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
        }
        KeReleaseSpinLock(&a->ContextLock,old);
    }
    KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    if(InterlockedExchange(&a->SchedulerDpcPending,0))a->Dxgk.DxgkCbNotifyDpc(a->Dxgk.DeviceHandle);
}
static NTSTATUS Dispatch(PVOID context,ULONG source,PVIDEO_REQUEST_PACKET packet) {
    UNREFERENCED_PARAMETER(context);UNREFERENCED_PARAMETER(source);packet->StatusBlock->Status=1;return STATUS_NOT_SUPPORTED;
}
static NTSTATUS Children(PVOID context,PDXGK_CHILD_DESCRIPTOR descriptors,ULONG bytes) {
    UNREFERENCED_PARAMETER(context);
    if(bytes<3*sizeof(*descriptors))return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(descriptors,bytes);
    descriptors[0].ChildDeviceType=TypeVideoOutput;
    descriptors[0].ChildUid=0;
    descriptors[0].ChildCapabilities.HpdAwareness=HpdAwarenessAlwaysConnected;
    descriptors[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology=D3DKMDT_VOT_INTERNAL;
    descriptors[1].ChildDeviceType=TypeVideoOutput;
    descriptors[1].ChildUid=1;
    descriptors[1].ChildCapabilities.HpdAwareness=HpdAwarenessInterruptible;
    descriptors[1].ChildCapabilities.Type.VideoOutput.InterfaceTechnology=D3DKMDT_VOT_DISPLAYPORT_EXTERNAL;
    return STATUS_SUCCESS;
}
static NTSTATUS ChildStatus(PVOID context,PDXGK_CHILD_STATUS status,BOOLEAN nonDestructive) {
    UNREFERENCED_PARAMETER(nonDestructive);
    if(status->ChildUid>1)return STATUS_INVALID_PARAMETER;
    if(status->Type!=StatusConnection)return STATUS_NOT_SUPPORTED;
    status->HotPlug.Connected=(status->ChildUid==0)?TRUE:A830DpIsConnected(context);
    return STATUS_SUCCESS;
}
VOID A830MiniportIndicateDpPlug(PVOID adapter,BOOLEAN connected) {
    A830_ADAPTER *a=adapter;
    if(!a || !a->Dxgk.DeviceHandle || !a->Dxgk.DxgkCbIndicateChildStatus)return;
    DXGK_CHILD_STATUS st;RtlZeroMemory(&st,sizeof(st));
    st.Type=StatusConnection;
    st.ChildUid=1;
    st.HotPlug.Connected=connected;
    (VOID)a->Dxgk.DxgkCbIndicateChildStatus(a->Dxgk.DeviceHandle,&st);
}
NTSTATUS A830DpPowerRail(PVOID adapter,BOOLEAN on) {
    A830_ADAPTER *a=adapter;
    if(!a)return STATUS_INVALID_PARAMETER;
    if(on) {
        if(!a->TimerResActual && !a->Stopping) {
            a->TimerResActual=ExSetTimerResolution(5000,TRUE);
        }
        a->Hardware.DisplayInactive=FALSE;
        a->Hardware.PanelEnginesStopped=FALSE;
        if(ReadAcquire(&a->Hardware.HostRailsIdle)!=0)GpuHostRailsSet(&a->Hardware,0);
    } else if(!a->PanelOn && !a->Stopping) {
        /* 外接显示器拔出/关闭且内置面板已熄屏时，恢复息屏降轨省电 */
        if(a->TimerResActual) {
            ExSetTimerResolution(0,FALSE);
            a->TimerResActual=0;
        }
        a->Hardware.DisplayInactive=TRUE;
        a->Hardware.PanelEnginesStopped=A830DpuEnginesStopped(a);
        GpuHostRailsSet(&a->Hardware,a->Hardware.PanelEnginesStopped?2:1);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY MonitorLink(HANDLE adapter,DXGKARG_UPDATEMONITORLINKINFO *p) {
    if(p->VideoPresentTargetId>1)return STATUS_INVALID_PARAMETER;
    p->MonitorLinkInfo.Capabilities.Value=0;p->MonitorLinkInfo.DitheringSupport.Value=0;
    if(p->VideoPresentTargetId==0 && A830DpuEnabled(adapter)) {
        p->MonitorLinkInfo.Capabilities.WideColorSpace=p->MonitorLinkInfo.Capabilities.HighColorSpace=1;
        p->MonitorLinkInfo.Capabilities.DynamicColorSpace=1;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Descriptor(PVOID context,ULONG child,PDXGK_DEVICE_DESCRIPTOR descriptor) {
    if(child>1 || !descriptor || !descriptor->DescriptorBuffer)return STATUS_INVALID_PARAMETER;
    if(child==1) {
        ULONG copied=A830DpCopyEdid(context,descriptor->DescriptorOffset,descriptor->DescriptorBuffer,descriptor->DescriptorLength);
        return copied?STATUS_SUCCESS:STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    }
    if(descriptor->DescriptorOffset>=128)return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    UCHAR edid[128];A830Edid(context,edid);
    ULONG bytes=min(descriptor->DescriptorLength,128-descriptor->DescriptorOffset);
    RtlCopyMemory(descriptor->DescriptorBuffer,edid+descriptor->DescriptorOffset,bytes);return STATUS_SUCCESS;
}
static NTSTATUS Power(PVOID context,ULONG uid,DEVICE_POWER_STATE state,POWER_ACTION action) {
    A830_ADAPTER *a=context;
    if(state<PowerDeviceD0 || state>PowerDeviceD3)return STATUS_INVALID_PARAMETER;
    InterlockedIncrement(&a->PowerCalls);
    InterlockedExchange(&a->LastPowerUid,(LONG)uid);
    InterlockedExchange(&a->LastPowerState,(LONG)state);
    InterlockedExchange(&a->LastPowerAction,(LONG)action);
    if(uid==1) {
        A830DpSetActive(a,state==PowerDeviceD0);
        return STATUS_SUCCESS;
    }
    if(uid==DISPLAY_ADAPTER_HW_ID) {
        A830DpSetSystemAwake(a,state==PowerDeviceD0);
    }
    return A830DisplayPower(context,uid,state==PowerDeviceD0);
}
static VOID Unload(VOID){A830BridgeDestroy();}
static NTSTATUS APIENTRY Collect(HANDLE adapter,const DXGKARG_COLLECTDBGINFO *p) {
    /* Snapshot only scalar KMD state, before an attempted reset can block.
       Never acquire a lock, touch MMIO, chase a job pointer or write a file
       from this callback. No CPU addresses or page-frame numbers. */
    A830_ADAPTER *a=adapter;
    if(!a || !p || !p->pBuffer || p->BufferSize<8)return STATUS_NOT_SUPPORTED;
    ULONGLONG rec[22]={0};
    rec[0]=0x4741494430333841ULL; /* A830DIAG, little endian */
    rec[1]=p->Reason;rec[2]=KeQueryInterruptTime();
    rec[3]=(ULONG)ReadAcquire(&a->Generation);
    rec[4]=(ULONG)ReadAcquire(&a->Failed);
    rec[5]=(ULONG)ReadAcquire((volatile LONG *)&a->Hardware.Fault);
    rec[6]=(ULONG)ReadAcquire(&a->Hardware.VmFaultState);
    if(rec[6]==2){
        rec[7]=a->Hardware.VmFaultTime;rec[8]=a->Hardware.VmFaultFsr;
        rec[9]=a->Hardware.VmFaultSyn;rec[10]=a->Hardware.VmFaultFar;
        KeMemoryBarrier();
        if(ReadAcquire(&a->Hardware.VmFaultState)!=2 || rec[3]!=(ULONG)ReadAcquire(&a->Generation)
            || rec[7]!=a->Hardware.VmFaultTime){
            rec[6]=3;rec[7]=0;rec[8]=0;rec[9]=0;rec[10]=0;
        }
    }
    rec[11]=(ULONG)ReadAcquire(&a->ResetStage);
    rec[12]=(ULONG)ReadAcquire(&a->FaultReportState);
    rec[13]=(ULONG)ReadAcquire(&a->BridgeBusy);
    rec[14]=(ULONG)ReadAcquire(&A830ClientDrainCount);
    rec[15]=(ULONG)ReadAcquire(&a->ContextDrainCount);
    rec[16]=(ULONG)ReadAcquire(&a->ResetEngineCalls);rec[17]=(ULONG)ReadAcquire(&a->ResetEngineDeclined);
    rec[18]=(ULONG)ReadAcquire(&a->ResetAdapterCalls);rec[19]=(ULONG)ReadAcquire(&a->RestartCalls);
    rec[20]=(ULONG)ReadAcquire(&a->Stopping);rec[21]=(ULONG)ReadAcquire(&a->Resetting);
    SIZE_T len=p->BufferSize<sizeof(rec)?p->BufferSize:sizeof(rec);
    RtlCopyMemory(p->pBuffer,rec,len);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY StopCapture(HANDLE adapter,const DXGKARG_STOPCAPTURE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY StablePower(HANDLE adapter,const DXGKARG_SETSTABLEPOWERSTATE *p) {
    GPU *g=&((A830_ADAPTER *)adapter)->Hardware;
    if(!g->Online || g->Fault)return STATUS_DEVICE_NOT_READY;
    InterlockedExchange(&g->StablePower,!!p->Enabled);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Calibrate(HANDLE adapter,UINT32 node,UINT32 engine,DXGKARG_CALIBRATEGPUCLOCK *p) {
    A830_ADAPTER *a=adapter;if(node || engine)return STATUS_INVALID_PARAMETER;
    ULONGLONG counter;LARGE_INTEGER before=KeQueryPerformanceCounter(NULL);
    NTSTATUS status=a->BridgeAttached?A830BridgeTimestamp(&counter):GpuTimestamp(&a->Hardware,&counter);
    if(!NT_SUCCESS(status))return status;
    LARGE_INTEGER after=KeQueryPerformanceCounter(NULL);RtlZeroMemory(p,sizeof(*p));
    p->GpuFrequency=19200000;p->GpuClockCounter=counter;
    p->CpuClockCounter=(ULONGLONG)before.QuadPart+((ULONGLONG)(after.QuadPart-before.QuadPart)/2);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Present(HANDLE context,DXGKARG_PRESENT *p) {
    if(!p)return STATUS_INVALID_PARAMETER;
    if(p->Flags.Flip || p->Flags.FlipWithMultiPlaneOverlay || p->Flags.RedirectedFlip) {
        p->pDmaBuffer=NULL;return STATUS_SUCCESS;
    }
    if(!p->Flags.Blt && !p->Flags.ColorFill)return STATUS_NOT_SUPPORTED;
    A830_CONTEXT *ctx=context;
    BOOLEAN noPatch=ctx && (ctx->Virtual || ctx->System);
    A830_ALLOCATION *src=NULL,*dst=NULL;
    ULONG srcSeg=0,dstSeg=0;
    ULONGLONG srcPhys=0,dstPhys=0;
    if(noPatch) {
        if(p->pAllocationInfo) {
            if(p->Flags.Blt) {
                src=p->pAllocationInfo[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation;
                srcSeg=p->pAllocationInfo[DXGK_PRESENT_SOURCE_INDEX].SegmentId;
                srcPhys=(ULONGLONG)p->pAllocationInfo[DXGK_PRESENT_SOURCE_INDEX].PhysicalAddress.QuadPart;
            }
            dst=p->pAllocationInfo[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation;
            dstSeg=p->pAllocationInfo[DXGK_PRESENT_DESTINATION_INDEX].SegmentId;
            dstPhys=(ULONGLONG)p->pAllocationInfo[DXGK_PRESENT_DESTINATION_INDEX].PhysicalAddress.QuadPart;
        }
    } else if(p->pAllocationList) {
        if(p->Flags.Blt)src=p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation;
        dst=p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation;
    }
    /* 无有效目标或源（如窗口最小化/遮挡时的空 Present），作为无操作安全放行 */
    if(!dst || (p->Flags.Blt && !src)) {
        p->pDmaBuffer=NULL;return STATUS_SUCCESS;
    }
    if(!p->pDmaBuffer || p->DmaSize<sizeof(ULONG) ||
       !p->pDmaBufferPrivateData || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    A830_DMA *dma=p->pDmaBufferPrivateData;
    RtlZeroMemory(dma,sizeof(*dma));
    dma->Operation=p->Flags.ColorFill?13u:12u;
    dma->Source=src;dma->Destination=dst;
    dma->Value=p->Color;dma->Offset=p->Flags.Value;
    dma->SrcSegment=srcSeg;dma->DstSegment=dstSeg;
    dma->SrcPhysical=srcPhys;dma->DstPhysical=dstPhys;
    dma->SrcRect=p->SrcRect;dma->DstRect=p->DstRect;
    if(p->SubRectCnt && p->pDstSubRects) {
        if(p->SubRectCnt<=A830_MAX_PRESENT_SUBRECTS) {
            dma->SubRectCount=p->SubRectCnt;
            RtlCopyMemory(dma->SubRects,p->pDstSubRects,p->SubRectCnt*sizeof(RECT));
        } else {
            RECT u=p->pDstSubRects[0];
            for(ULONG i=1;i<p->SubRectCnt;i++) {
                if(p->pDstSubRects[i].left<u.left)u.left=p->pDstSubRects[i].left;
                if(p->pDstSubRects[i].top<u.top)u.top=p->pDstSubRects[i].top;
                if(p->pDstSubRects[i].right>u.right)u.right=p->pDstSubRects[i].right;
                if(p->pDstSubRects[i].bottom>u.bottom)u.bottom=p->pDstSubRects[i].bottom;
            }
            dma->SubRectCount=1;dma->SubRects[0]=u;
        }
    }
    *(PULONG)p->pDmaBuffer=0x50524553u;
    if(!noPatch && p->pPatchLocationListOut && p->PatchLocationListOutSize>=1) {
        D3DDDI_PATCHLOCATIONLIST *patch=p->pPatchLocationListOut;
        RtlZeroMemory(patch,sizeof(*patch));
        patch->AllocationIndex=DXGK_PRESENT_DESTINATION_INDEX;
        patch->PatchOffset=0;
        p->pPatchLocationListOut++;
    }
    p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+sizeof(ULONG);
    p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(A830_DMA);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY ControlInterrupt(HANDLE adapter,DXGK_INTERRUPT_TYPE type,BOOLEAN enabled) {
    A830_ADAPTER *a=adapter;
    if(type==DXGK_INTERRUPT_CRTC_VSYNC || type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY ||
       type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2) {
        LONG bit=1L<<type;
        LONG mask=enabled?(InterlockedOr(&a->VsyncMask,bit)|bit):(InterlockedAnd(&a->VsyncMask,~bit)&~bit);
        if(mask) {
            DXGK_INTERRUPT_TYPE notification=(mask&(1L<<DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2))?
                DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2:(mask&(1L<<DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY))?
                DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY:DXGK_INTERRUPT_CRTC_VSYNC;
            InterlockedExchange(&a->VsyncNotificationType,notification);
        }
        BOOLEAN active=mask!=0;
        InterlockedExchange(&a->VsyncEnabled,active);A830DpuEnableVsync(a,active);A830WakeDisplay(a);
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY ControlInterrupt2(HANDLE adapter,const DXGKARG_CONTROLINTERRUPT2 p) {
    return ControlInterrupt(adapter,p.InterruptType,p.InterruptState==DXGK_INTERRUPT_ENABLE);
}
static NTSTATUS APIENTRY Cancel(HANDLE adapter,const DXGKARG_CANCELCOMMAND *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->DmaBufferPrivateDataSize>=sizeof(A830_DMA)) {
        A830_DMA *dma=p->pDmaBufferPrivateData;
        A830CancelRendered(adapter,dma);
    }
    return STATUS_SUCCESS;
}
static VOID ResetDevice(PVOID context) {
    A830_ADAPTER *a=context;A830SetFailure(a,STATUS_DEVICE_HARDWARE_ERROR);
    /* Bugcheck callbacks cannot wait or delete timers. Restore inherited
       framebuffer addresses using the dedicated MMIO-only DPU hook. */
    A830DpuRestoreRegisters(a);
    if(a->Hardware.Powered && a->Hardware.Stage>=6){Gw(&a->Hardware,REG_A8XX_CP_SQE_CNTL,3);Gw(&a->Hardware,REG_A8XX_RBBM_INT_0_MASK,0);}
}
static NTSTATUS Interface(PVOID context,PQUERY_INTERFACE query) {
    return A830BrightnessInterface(context,query);
}
static NTSTATUS APIENTRY CreateDevice(HANDLE adapter,DXGKARG_CREATEDEVICE *p) {
    A830_DEVICE *d=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*d),GPU_TAG);if(!d)return STATUS_INSUFFICIENT_RESOURCES;
    d->Adapter=adapter;d->Process=p->hKmdProcess;p->hDevice=d;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY CreateProcess(HANDLE adapter,DXGKARG_CREATEPROCESS *p) {
    A830_ADAPTER *a=adapter;
    if(p->Flags.VirtualMachineProcess || p->Flags.VirtualMachineWorkerProcess)return STATUS_NOT_SUPPORTED;
    A830_PROCESS *process=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*process),GPU_TAG);if(!process)return STATUS_INSUFFICIENT_RESOURCES;
    process->Owner=PsGetCurrentProcess();ObReferenceObject(process->Owner);KeInitializeMutex(&process->Lock,0);
    process->System=p->Flags.SystemProcess!=0;
    if(!process->System && a->Dxgk.DxgkCbReserveGpuVirtualAddressRange) {
        process->Reserved=TRUE;
        for(ULONG i=0;i<2 && process->Reserved;i++) {
            DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE range={0};range.hDxgkProcess=p->hDxgkProcess;
            range.BaseAddress=i?A830_SHARED_BASE:0x40000000;
            range.SizeInBytes=i?GPU_VA_END-range.BaseAddress:GPU_CLIENT_VA_BASE-range.BaseAddress;range.Alignment=0x200000;
            NTSTATUS status=a->Dxgk.DxgkCbReserveGpuVirtualAddressRange(a->Dxgk.DeviceHandle,&range);
            process->Reserved=NT_SUCCESS(status) && range.StartVirtualAddress==range.BaseAddress;
        }
    }
    p->hKmdProcess=process;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY DestroyProcess(HANDLE adapter,HANDLE handle) {
    UNREFERENCED_PARAMETER(adapter);A830_PROCESS *process=handle;
    ObDereferenceObject(process->Owner);ExFreePoolWithTag(process,GPU_TAG);return STATUS_SUCCESS;
}
static SIZE_T APIENTRY RootSize(HANDLE adapter,DXGKARG_GETROOTPAGETABLESIZE *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->PhysicalAdapterIndex || p->NumberOfPte>512)return 0;
    p->NumberOfPte=512;return PAGE_SIZE;
}
static VOID APIENTRY SetRoot(HANDLE adapter,const DXGKARG_SETROOTPAGETABLE *p) {
    A830_ADAPTER *a=adapter;A830_CONTEXT *c=p->hContext;NTSTATUS status=STATUS_INVALID_PARAMETER;ULONGLONG physical;
    if(!c || c->Adapter!=a){status=STATUS_INVALID_HANDLE;goto fail;}
    if(p->NumEntries!=512){status=STATUS_INVALID_BUFFER_SIZE;goto fail;}
    status=A830PhysicalAddress(a,p->Address.SegmentId,p->Address.SegmentOffset,&physical);
    if(!NT_SUCCESS(status))goto fail;
    if(!physical || (physical&4095) || physical>>44){status=STATUS_INVALID_ADDRESS;goto fail;}
    if(c->System){InterlockedExchange64((volatile LONG64 *)&c->PagingRoot,physical);return;}
    if(!c->Virtual || !c->AddressSpace){status=STATUS_INVALID_DEVICE_STATE;goto fail;}
    A830_PROCESS *process=c->AddressSpace;
    KeWaitForSingleObject(&process->Lock,Executive,KernelMode,FALSE,NULL);
    status=A830SyncKernelMappings(a,process,physical,TRUE);if(NT_SUCCESS(status))process->Root=physical;
    KeReleaseMutex(&process->Lock,FALSE);
    if(NT_SUCCESS(status))return;
fail:
    A830SetFailure(a,status);KeSetEvent(&a->Wake,0,FALSE);
}
VOID A830BridgeDestroyDevice(PVOID device);
static NTSTATUS APIENTRY DestroyDevice(HANDLE device){A830BridgeDestroyDevice(device);ExFreePoolWithTag(device,GPU_TAG);return STATUS_SUCCESS;}
static NTSTATUS APIENTRY CreateContext(HANDLE device,DXGKARG_CREATECONTEXT *p) {

    A830_DEVICE *d=device;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineAffinity>1 ||
        (p->NodeOrdinal==1 && !p->Flags.VirtualAddressing) ||
        (p->Flags.VirtualAddressing && !p->Flags.SystemContext && (!d->Process || !d->Process->Reserved || p->PrivateDriverDataSize!=sizeof(A830_CONTEXT_DATA))))return STATUS_NOT_SUPPORTED;
    A830_CONTEXT *c=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*c),GPU_TAG);if(!c)return STATUS_INSUFFICIENT_RESOURCES;
    c->Adapter=d->Adapter;c->Process=PsGetCurrentProcess();c->AddressSpace=d->Process;c->Virtual=p->Flags.VirtualAddressing!=0;c->System=p->Flags.SystemContext!=0;c->Node=p->NodeOrdinal;
    ObReferenceObject(c->Process);ExInitializeRundownProtection(&c->Jobs);KeInitializeSpinLock(&c->TokenLock);InitializeListHead(&c->Rendered);
    if(p->PrivateDriverDataSize) {
        if(p->PrivateDriverDataSize!=sizeof(A830_CONTEXT_DATA) || !p->pPrivateDriverData) {

            ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return STATUS_INVALID_PARAMETER;
        }
        A830_CONTEXT_DATA data;
        __try {RtlCopyMemory(&data,p->pPrivateDriverData,sizeof(data));}
        __except(EXCEPTION_EXECUTE_HANDLER){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return GetExceptionCode();}
        if(data.Version!=A830_ABI_VERSION || data.Reserved || !data.CompletionEvent){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return STATUS_INVALID_PARAMETER;}
        NTSTATUS status=ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)data.CompletionEvent,EVENT_MODIFY_STATE,*ExEventObjectType,
            UserMode,(PVOID *)&c->Completion,NULL);
        if(!NT_SUCCESS(status)){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return status;}
        status=A830ContextStart(c,&data);
        if(!NT_SUCCESS(status)){ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return status;}
        __try {RtlCopyMemory(p->pPrivateDriverData,&data,sizeof(data));}
        __except(EXCEPTION_EXECUTE_HANDLER){A830ContextStop(c);ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return GetExceptionCode();}

    }
    p->hContext=c;RtlZeroMemory(&p->ContextInfo,sizeof(p->ContextInfo));
    p->ContextInfo.DmaBufferSize=A830_DMA_BYTES;p->ContextInfo.DmaBufferPrivateDataSize=sizeof(A830_DMA);
    p->ContextInfo.Caps.NoPatchingRequired=c->Virtual || c->System;
    p->ContextInfo.AllocationListSize=128;p->ContextInfo.PatchLocationListSize=128;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY DestroyContext(HANDLE context){A830_CONTEXT *c=context;A830ContextStop(c);if(c->Completion)ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(context,GPU_TAG);return STATUS_SUCCESS;}
static NTSTATUS APIENTRY Open(HANDLE device,const DXGKARG_OPENALLOCATION *p) {
    A830_DEVICE *d=device;

    for(ULONG i=0;i<p->NumAllocations;i++) {
        DXGKARGCB_GETHANDLEDATA data={0};data.hObject=p->pOpenAllocation[i].hAllocation;data.Type=DXGK_HANDLE_ALLOCATION;
        PVOID allocation=NULL;
        if(d->Adapter->Dxgk.DxgkCbAcquireHandleData && d->Adapter->Dxgk.DxgkCbReleaseHandleData) {
            DXGKARG_RELEASE_HANDLE release=NULL;
            allocation=d->Adapter->Dxgk.DxgkCbAcquireHandleData(&data,&release);
            if(release){DXGKARGCB_RELEASEHANDLEDATA args={release,DXGK_HANDLE_ALLOCATION};d->Adapter->Dxgk.DxgkCbReleaseHandleData(args);}
        } else allocation=d->Adapter->Dxgk.DxgkCbGetHandleData(&data);
        if(!allocation)return STATUS_INVALID_HANDLE;
        p->pOpenAllocation[i].hDeviceSpecificAllocation=allocation;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Close(HANDLE device,const DXGKARG_CLOSEALLOCATION *p) {
    UNREFERENCED_PARAMETER(device);UNREFERENCED_PARAMETER(p);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Describe(HANDLE adapter,DXGKARG_DESCRIBEALLOCATION *p) {
    A830_ALLOCATION *a=p->hAllocation;
    p->Width=a->Resource.Width;p->Height=a->Resource.Height;p->Format=a->Resource.Format;
    p->MultisampleMethod.NumSamples=1;p->MultisampleMethod.NumQualityLevels=0;
    p->RefreshRate=A830Signal(adapter).VSyncFreq;
    p->Rotation=a->Resource.Rotation?(D3DDDI_ROTATION)a->Resource.Rotation:D3DDDI_ROTATION_IDENTITY;
    p->PrivateDriverFormatAttribute=0;p->Flags.Value=0;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Fence(HANDLE adapter,DXGKARG_QUERYCURRENTFENCE *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->CurrentFence=a->Completed[p->NodeOrdinal];return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Preempt(HANDLE adapter,const DXGKARG_PREEMPTCOMMAND *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    a->Preemption[p->NodeOrdinal]=p->PreemptionFenceId;InterlockedOr(&a->PreemptPending,1L<<p->NodeOrdinal);KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Metadata(HANDLE adapter,UINT node,DXGKARG_GETNODEMETADATA *p) {
    UNREFERENCED_PARAMETER(adapter);if(node>=A830_NODE_COUNT)return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(p,sizeof(*p));p->EngineType=DXGK_ENGINE_TYPE_3D;
    p->GpuMmuSupported=node==1;
    return RtlStringCchCopyW(p->FriendlyName,RTL_NUMBER_OF(p->FriendlyName),L"Qualcomm Adreno 830");
}
/* 仅在发生 TDR/引擎复位时记录一次紧凑黑匣子快照，平时零开销 */
static VOID CaptureTdrDiagPre(A830_ADAPTER *a,ULONGLONG snap[24]) {
    RtlZeroMemory(snap,24*sizeof(ULONGLONG));
    snap[0]=KeQueryInterruptTime();
    snap[1]=(ULONGLONG)InterlockedIncrement64(&a->StatTdrCount);
    snap[2]=((ULONGLONG)a->Hardware.Fault<<32)|(ULONG)ReadAcquire(&a->Failed);
    ULONG flags=
        (a->Hardware.Online?1u:0u)|
        (a->Hardware.Powered?2u:0u)|
        (a->PanelOn?4u:0u)|
        (a->MonitorOn?8u:0u)|
        (a->AdapterOn?16u:0u)|
        (ReadAcquire(&a->DisplayBlanked)?32u:0u)|
        (a->Hardware.DisplayInactive?64u:0u)|
        ((a->Hardware.Stage&0xFFu)<<8)|
        ((a->Hardware.PerfIndex&0xFFu)<<16)|
        (((ULONG)ReadAcquire(&a->LastPowerState)&0xFFu)<<24);
    snap[3]=((ULONGLONG)(ULONG)ReadAcquire(&a->PowerCalls)<<32)|flags;
    snap[4]=((ULONGLONG)(ULONG)ReadAcquire(&a->LastPowerAction)<<32)|(ULONG)ReadAcquire(&a->LastPowerUid);
    ULONG pendingCnt=0,inflightCnt=0;
    ULONGLONG firstHwFence=0,firstWddm=0;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    for(PLIST_ENTRY e=a->Pending.Flink;e!=&a->Pending && pendingCnt<0xFFFF;e=e->Flink)pendingCnt++;
    for(PLIST_ENTRY e=a->Inflight.Flink;e!=&a->Inflight && inflightCnt<0xFFFF;e=e->Flink) {
        if(!inflightCnt) {
            A830_JOB *j=CONTAINING_RECORD(e,A830_JOB,Entry);
            firstHwFence=j->HardwareFence;
            firstWddm=((ULONGLONG)((j->Node<<16)|(j->Dma.Operation&0xFFFFu))<<32)|j->Fence;
        }
        inflightCnt++;
    }
    snap[6]=((ULONGLONG)a->Completed[0]<<32)|a->LastSubmitted[0];
    snap[7]=((ULONGLONG)a->Completed[1]<<32)|a->LastSubmitted[1];
    KeReleaseSpinLock(&a->QueueLock,old);
    ULONG misc=(QcomGpuScanoutBusy(a)?1u:0u)|(((ULONG)ReadAcquire(&a->PreemptPending)&0xFFu)<<8);
    snap[5]=(ULONGLONG)(pendingCnt&0xFFFFu)|((ULONGLONG)(inflightCnt&0xFFFFu)<<16)|
        ((ULONGLONG)((ULONG)ReadAcquire(&a->CpuBarriers)&0xFFFFu)<<32)|((ULONGLONG)(misc&0xFFFFu)<<48);
    snap[8]=((ULONGLONG)a->IrqWrite<<32)|a->IrqRead;
    snap[9]=((ULONGLONG)(ULONG)InterlockedCompareExchange64(&a->StatIrqCount,0,0)<<32)|a->IrqNotified;
    snap[10]=(ULONGLONG)InterlockedCompareExchange64(&a->StatIrqPollRescue,0,0);
    snap[11]=a->Hardware.Submitted;
    if(a->Hardware.Memory.Cpu) {
        snap[12]=*(volatile ULONGLONG *)a->Hardware.Memory.Cpu;
        snap[14]=((ULONGLONG)*(volatile ULONG *)(a->Hardware.Memory.Cpu+68)<<32)|*(volatile ULONG *)(a->Hardware.Memory.Cpu+64);
    }
    snap[13]=((ULONGLONG)a->Hardware.ReadIndex<<32)|a->Hardware.WriteIndex;
    if(a->Hardware.Registers && a->Hardware.Powered) {
        if(a->Hardware.Stage>=6) {
            snap[15]=((ULONGLONG)Gr(&a->Hardware,REG_A6XX_CP_RB_WPTR)<<32)|Gr(&a->Hardware,REG_A6XX_CP_RB_RPTR);
            snap[16]=((ULONGLONG)Gr(&a->Hardware,REG_A8XX_RBBM_INT_0_STATUS)<<32)|Gr(&a->Hardware,REG_A8XX_CP_SQE_CNTL);
        }
        if(a->Hardware.Stage>=4) {
            snap[17]=((ULONGLONG)Gr(&a->Hardware,REG_A6XX_GMU_AO_HOST_INTERRUPT_STATUS)<<32)|Gr(&a->Hardware,REG_A6XX_GMU_CM3_FW_INIT_RESULT);
            snap[18]=((ULONGLONG)Gr(&a->Hardware,REG_A6XX_GMU_HFI_CTRL_STATUS)<<32)|Gr(&a->Hardware,REG_A6XX_GMU_GMU2HOST_INTR_INFO);
        }
    }
    snap[19]=((ULONGLONG)(ULONG)InterlockedCompareExchange64(&a->StatAllocFail,0,0)<<32)|(ULONG)ReadAcquire(&a->Hardware.DvfsFailures);
    snap[22]=firstHwFence;
    snap[23]=firstWddm;
}
/* A VM0 translation fault with BOTH hardware and scheduler latched as
   failed invalidates the shared address space. StopWorker tears down all
   contexts, including those unrelated to the oldest IRQ fence. Decline
   engine-only recovery before touching the queues in that one case.
   Windows owns escalation. Ordinary hangs keep the original DDI path. */
BOOLEAN A830NeedsAdapterRecovery(A830_ADAPTER *a) {
    GPU *g=&a->Hardware;
    return ReadAcquire(&a->Failed)==STATUS_DEVICE_HARDWARE_ERROR &&
        ReadAcquire((volatile LONG *)&g->Fault)==STATUS_DEVICE_HARDWARE_ERROR &&
        ReadAcquire(&g->VmFaultState)==2 && (g->VmFaultFsr&2u)!=0;
}
static NTSTATUS ResetToFence(A830_ADAPTER *a,ULONG aborted[A830_NODE_COUNT]) {
    InterlockedExchange(&a->ResetStage,1);
    ULONGLONG diag[24];
    ULONGLONG hang[16];
    CaptureTdrDiagPre(a,diag);
    RtlZeroMemory(hang,sizeof(hang));
    hang[0]=a->Hardware.Vm[0].Tables.Physical;
    hang[1]=a->Hardware.Vm[1].Tables.Physical;
    hang[2]=a->Hardware.LastIbAddr;
    hang[3]=((ULONGLONG)a->Hardware.LastIbCount<<32)|a->Hardware.LastIbWords;
    hang[4]=a->Hardware.LastContextCookie;
    hang[5]=a->Hardware.LastRoot;
    if(a->Hardware.Registers && a->Hardware.Powered) {
        if(a->Hardware.CbBase) {
            PUCHAR cb=a->Hardware.Registers+0xA0000+a->Hardware.CbBase;
            hang[6]=((ULONGLONG)GpuRead(cb,0x58)<<32)|GpuRead(cb,0x00);
            hang[7]=((ULONGLONG)GpuRead(cb,0x64)<<32)|GpuRead(cb,0x60);
            hang[8]=((ULONGLONG)GpuRead(cb,0x04)<<32)|GpuRead(cb,0x68);
            hang[9]=((ULONGLONG)GpuRead(cb,0x24)<<32)|GpuRead(cb,0x20);
        }
        if(a->Hardware.Stage>=6) {
            hang[10]=((ULONGLONG)Gr(&a->Hardware,REG_A8XX_RBBM_INT_0_STATUS)<<32)|Gr(&a->Hardware,REG_A6XX_GMU_RBBM_INT_UNMASKED_STATUS);
            hang[11]=((ULONGLONG)Gr(&a->Hardware,REG_A6XX_CP_RB_WPTR)<<32)|Gr(&a->Hardware,REG_A6XX_CP_RB_RPTR);
        }
    }
    hang[12]=a->Hardware.Submitted;
    hang[13]=a->Hardware.Memory.Cpu?*(volatile ULONGLONG *)a->Hardware.Memory.Cpu:0;
    hang[14]=a->Memory.Segment.Physical;
    hang[15]=a->Memory.PresentStaging.Physical;
    InterlockedExchange(&a->Resetting,1);
    KeClearEvent(&a->ResetDone);
    /* Discard stale failure notification state from the previous generation
       so a restarted worker cannot report it again. */
    InterlockedExchange64(&a->FaultFence,0);
    InterlockedExchange((volatile LONG *)&a->Hardware.HangCause,0);
    a->Hardware.LastRbbmIntStatus=0;
    InterlockedExchange(&a->ResetStage,2);
    ULONG boundary[A830_NODE_COUNT];A830FreezeFences(a,boundary);StopWorker(a);
    NTSTATUS status;
    InterlockedExchange(&a->ResetStage,6);
    if(a->BridgeAttached)status=A830BridgeReset();
    else {GpuStop(&a->Hardware);status=GpuStart(&a->Hardware);}
    InterlockedExchange(&a->ResetStage,7);
    if(NT_SUCCESS(status))status=A830Map(a,&a->Memory.Segment,A830_SEGMENT_ADDRESS);
    if(NT_SUCCESS(status))status=A830Map(a,&a->Memory.Commands,A830_COMMAND_ADDRESS);
    if(NT_SUCCESS(status) && a->Memory.PresentStaging.Mdl)status=A830Map(a,&a->Memory.PresentStaging,A830_PRESENT_STAGING_ADDRESS);
    if(NT_SUCCESS(status))status=A830SharedRestore(a);
    if(NT_SUCCESS(status))status=QcomGpuScanoutAfterReset(a);
    if(NT_SUCCESS(status)) {
        /* All WDDM work up to this snapshot has now been quiesced/aborted.
           Do not use Hardware.Submitted: scanout copies have private fences. */
        for(ULONG node=0;node<A830_NODE_COUNT;node++)a->Completed[node]=aborted[node]=boundary[node];
    }
    InterlockedExchange(&a->ResetStage,8);
    if(NT_SUCCESS(status))status=StartWorker(a);
    A830SetFailure(a,NT_SUCCESS(status)?0:status);InterlockedExchange(&a->PreemptPending,0);
    InterlockedExchange(&a->Resetting,0);
    KeSetEvent(&a->ResetDone,IO_NO_INCREMENT,FALSE);
    InterlockedExchange(&a->ResetStage,NT_SUCCESS(status)?9:10);
    diag[20]=((ULONGLONG)(ULONG)ReadAcquire(&a->Generation)<<32)|(ULONG)status;
    diag[21]=((ULONGLONG)boundary[1]<<32)|boundary[0];
    if(KeGetCurrentIrql()==PASSIVE_LEVEL) {
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiTdrDiag",REG_BINARY,diag,sizeof(diag));
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiGpuHangDiag",REG_BINARY,hang,sizeof(hang));
    }
    return status;
}
static NTSTATUS APIENTRY Reset(HANDLE adapter) {
    A830_ADAPTER *a=adapter;InterlockedIncrement(&a->ResetAdapterCalls);
    ULONG aborted[A830_NODE_COUNT]={0};return ResetToFence(a,aborted);
}
static NTSTATUS APIENTRY Restart(HANDLE adapter) {
    A830_ADAPTER *a=adapter;InterlockedIncrement(&a->RestartCalls);
    if(a->Thread)return STATUS_SUCCESS;
    if(a->Failed)return (NTSTATUS)a->Failed;
    return StartWorker(a);
}
static NTSTATUS APIENTRY EngineGroup(HANDLE adapter,DXGKARG_QUERYDEPENDENTENGINEGROUP *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->DependentNodeOrdinalMask=(1u<<A830_NODE_COUNT)-1;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY EngineStatus(HANDLE adapter,DXGKARG_QUERYENGINESTATUS *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->EngineStatus.Value=0;p->EngineStatus.Responsive=!a->Failed;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY ResetEngine(HANDLE adapter,DXGKARG_RESETENGINE *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    InterlockedIncrement(&a->ResetEngineCalls);
    if(A830NeedsAdapterRecovery(a)) {
        InterlockedIncrement(&a->ResetEngineDeclined);
        return STATUS_UNSUCCESSFUL;
    }
    ULONG aborted[A830_NODE_COUNT]={0};NTSTATUS status=ResetToFence(a,aborted);
    if(NT_SUCCESS(status))p->LastAbortedFenceId=aborted[p->NodeOrdinal];
    return NT_SUCCESS(status)?Restart(a):status;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING path) {

    DRIVER_INITIALIZATION_DATA d={0};d.Version=DXGKDDI_INTERFACE_VERSION;
    d.DxgkDdiAddDevice=Add;d.DxgkDdiStartDevice=Start;d.DxgkDdiStopDevice=A830AdapterStop;d.DxgkDdiRemoveDevice=Remove;
    d.DxgkDdiInterruptRoutine=Interrupt;d.DxgkDdiDpcRoutine=Dpc;d.DxgkDdiDispatchIoRequest=Dispatch;
    d.DxgkDdiQueryChildRelations=Children;d.DxgkDdiQueryChildStatus=ChildStatus;d.DxgkDdiQueryDeviceDescriptor=Descriptor;
    d.DxgkDdiUpdateMonitorLinkInfo=MonitorLink;
    d.DxgkDdiSetPowerState=Power;d.DxgkDdiResetDevice=ResetDevice;d.DxgkDdiUnload=Unload;d.DxgkDdiQueryInterface=Interface;
    d.DxgkDdiCollectDbgInfo=Collect;
    d.DxgkDdiStopCapture=StopCapture;d.DxgkDdiSetStablePowerState=StablePower;
    d.DxgkDdiCalibrateGpuClock=Calibrate;
    d.DxgkDdiPresent=Present;d.DxgkDdiControlInterrupt=ControlInterrupt;d.DxgkDdiCancelCommand=Cancel;
    d.DxgkDdiControlInterrupt2=ControlInterrupt2;
    d.DxgkDdiQueryAdapterInfo=A830Query;d.DxgkDdiCreateDevice=CreateDevice;d.DxgkDdiDestroyDevice=DestroyDevice;
    d.DxgkDdiCreateAllocation=A830CreateAllocation;d.DxgkDdiDestroyAllocation=A830DestroyAllocation;
    d.DxgkDdiOpenAllocation=Open;d.DxgkDdiCloseAllocation=Close;d.DxgkDdiDescribeAllocation=Describe;
    d.DxgkDdiGetStandardAllocationDriverData=A830StandardAllocation;
    d.DxgkDdiCreateContext=CreateContext;d.DxgkDdiDestroyContext=DestroyContext;
    d.DxgkDdiCreateProcess=CreateProcess;d.DxgkDdiDestroyProcess=DestroyProcess;
    d.DxgkDdiGetRootPageTableSize=RootSize;d.DxgkDdiSetRootPageTable=SetRoot;
    d.DxgkDdiSubmitCommandVirtual=A830SubmitVirtual;
    d.DxgkDdiRender=A830Render;d.DxgkDdiRenderKm=A830Render;d.DxgkDdiPatch=A830Patch;d.DxgkDdiSubmitCommand=A830Submit;
    d.DxgkDdiEscape=A830Escape;
    d.DxgkDdiBuildPagingBuffer=A830Paging;d.DxgkDdiPreemptCommand=Preempt;d.DxgkDdiQueryCurrentFence=Fence;
    d.DxgkDdiGetNodeMetadata=Metadata;d.DxgkDdiResetFromTimeout=Reset;d.DxgkDdiRestartFromTimeout=Restart;
    d.DxgkDdiQueryDependentEngineGroup=EngineGroup;d.DxgkDdiQueryEngineStatus=EngineStatus;d.DxgkDdiResetEngine=ResetEngine;
    A830DisplayDdi(&d);

    NTSTATUS status=DxgkInitialize(object,path,&d);
    if(NT_SUCCESS(status))status=A830BridgeInitialize(object);
    return status;
}
