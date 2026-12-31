#pragma once
#define DXGKDDI_INTERFACE_VERSION 0x10004
#include "../gpu.h"
#include <dispmprt.h>
#include <ntstrsafe.h>
#include "abi.h"
#include "memory-layout.h"
#include "fence-order.h"
#include "display-color.h"
#define A830_SEGMENT_ADDRESS 0x70000000ULL
#define A830_COMMAND_ADDRESS (A830_SEGMENT_ADDRESS+A830_SEGMENT_BYTES)
/* PresentStaging 必须位于 224MiB Segment (0x70000000..0x7E000000) 与 Commands (0x7E000000..0x7E010000) 之外 */
#define A830_PRESENT_STAGING_ADDRESS (A830_COMMAND_ADDRESS+0x200000ULL)
#define A830_PRESENT_STAGING_BYTES (2u*1024u*1024u)
#define A830_QUEUE_DEPTH 32
#define A830_NODE_COUNT 2
static __inline USHORT A830BacklightLevel(UCHAR brightness) {return (USHORT)(1+((ULONG)brightness*(0xDBBu-1)+50)/100);}
typedef struct A830_CONTEXT A830_CONTEXT;
typedef struct A830_PREPARED A830_PREPARED;
typedef struct A830_ALLOCATION A830_ALLOCATION;
typedef struct { PEPROCESS Owner; ULONGLONG Root; KMUTEX Lock; BOOLEAN Reserved,System,KernelMappingsValid; ULONGLONG KernelRoot,KernelVersion; LONG KernelAdapterGeneration; } A830_PROCESS;
typedef struct {
    KMUTEX Lock;
    ULONGLONG Bytes;
    SIZE_T PageCount;
    PPFN_NUMBER Pfns;
    PMDL Mapping;
} A830_SHARED_MEMORY;
typedef struct { GPU_BO Segment,Commands,PresentStaging; A830_SHARED_MEMORY Shared; } A830_MEMORY;
#define A830_MAX_PRESENT_SUBRECTS 8
typedef struct {
    ULONG Operation,Offset,Bytes,Value;
    PVOID Source,Destination;
    PMDL SourceMdl,DestinationMdl;
    ULONGLONG CommandAddress,Root,FenceValue;
    PEPROCESS Process;
    PKEVENT Completion;
    ULONGLONG Lease;
    A830_PREPARED *Prepared;
    A830_CONTEXT *Context;
    ULONGLONG Sequence;
    ULONG Count;
    ULONG SrcSegment,DstSegment,SubRectCount;
    ULONGLONG SrcPhysical,DstPhysical;
    RECT SrcRect,DstRect,SubRects[A830_MAX_PRESENT_SUBRECTS];
} A830_DMA;
typedef struct { LIST_ENTRY Entry; ULONGLONG HardwareFence; ULONG Fence,Node; BOOLEAN Dynamic; A830_DMA Dma; } A830_JOB;
typedef struct {
    GPU Hardware;
    PVOID Dpu,ScanoutPool,GpuScanout;
    PHYSICAL_ADDRESS GpuRegisters;
    ULONG GpuRegisterSize;
    DXGKRNL_INTERFACE Dxgk;
    A830_MEMORY Memory;
    KMUTEX PagingLock;
    DXGK_DISPLAY_INFORMATION DisplayInfo;
    volatile LONG DisplayRotation;
    SIZE_T FramebufferSize;
    BOOLEAN PanelOn,AdapterOn,MonitorOn;
    UCHAR Brightness;
    volatile USHORT PanelBrightness;
    volatile LONG DisplayBlanked,DisplayOverrides;
    BOOLEAN BrightnessQueued;
    PIO_WORKITEM BrightnessWork;
    KEVENT BrightnessIdle;
    KMUTEX DisplayPowerLock;
    PCALLBACK_OBJECT DisplayPowerCb;
    BOOLEAN BridgeAttached;
    ULONG TimerResActual;
    volatile LONG64 StatWakeCount,StatTickCount,StatNotifyCount,StatNotifySuppressed;
    volatile LONG VsyncEnabled;
    volatile LONG VsyncMask,VsyncNotificationType;
    volatile LONG RefreshRate;
    ULONG ScanoutPitch;
    ULONGLONG ScanoutAddress;
    ULONGLONG ScanoutPresentId;
    ULONG SourceFormat;
    volatile LONG SourceWidth,SourceHeight;
    volatile LONG SourceScaling,ScalingMode;
    volatile LONG HdrEnabled;
    /* 外接 DisplayPort (Target 1 / Source 1) 双屏状态 */
    volatile LONG ExtPathActive;
    volatile LONG ExtSourceId;     /* 0=镜像(Clone), 1=扩展/仅第二屏 */
    volatile LONG ExtWidth,ExtHeight,ExtRefreshHz;
    ULONG ExtFormat;
    ULONGLONG ExtScanoutAddress;
    ULONGLONG ExtScanoutPresentId;
    volatile LONG R8Std, R8Bo, R8Primary, R8Stage, R8Fail, R8Status, R8Peak, R8Slow;
    volatile LONG R11Caps1, R11Query[2], R11Null1, R11Yes1, R11Alloc1, R11Post1;
    volatile LONG R11Rotate1, R11Size1, R11SrcW, R11SrcH, R11DstW, R11DstH;
    volatile LONG R12Pair, R12PairOk, R12ModeOk, R12Orphan, R12Stale;
    volatile LONG R7Vsync, R7Type, R7Address, R7Mpo, R7Blank, R7BadContext;
    volatile LONG R7Visible, R7Initial, R7Ack, R7Reported;
    /* One atomic publication: stream generation : period (100 ns, Q12). */
    volatile LONG64 ExtClock;
    volatile LONG ExtMissed;
    volatile LONG PrimaryPathActive;
    volatile LONG PrimarySourceId;
    volatile LONG ExtVsyncPending;
    HANDLE Thread;
    KEVENT Wake;
    KDPC DisplayWake;
    KSPIN_LOCK QueueLock;
    LIST_ENTRY Pending,Free;
    LIST_ENTRY Inflight;
    LIST_ENTRY Contexts;
    SINGLE_LIST_ENTRY RenderBuckets[128];
    KSPIN_LOCK ContextLock;
    volatile LONG64 FaultFence;
    struct { ULONGLONG HardwareFence,Sequence; ULONG Fence,Node; A830_CONTEXT *Context; PKEVENT Completion; } IrqRecords[128];
    volatile ULONG IrqRead,IrqWrite,IrqNotified;
    KSPIN_LOCK CompletionNotifyLock;
    volatile LONG WorkerBusy;
    A830_JOB Jobs[A830_QUEUE_DEPTH];
    volatile LONG Stopping,Failed,PreemptPending,SchedulerDpcPending,Generation,CpuBarriers;
    ULONG Completed[A830_NODE_COUNT],Preemption[A830_NODE_COUNT],LastSubmitted[A830_NODE_COUNT];
    DXGKARGCB_NOTIFY_INTERRUPT_DATA Notify;
    /* 待机与 TDR 稳定性/黑匣子诊断状态 */
    KEVENT ResetDone;
    volatile LONG Resetting;
    volatile LONG PowerCalls,LastPowerUid,LastPowerState,LastPowerAction;
    volatile LONG64 StatIrqCount,StatIrqPollRescue,StatTdrCount,StatAllocFail;
    /* Committed independent SDR source: format:height:width:pitch (16 bits each).
       Never derive its layout from asynchronous DPU target dimensions. */
    volatile LONG64 ExtLayout, ExtBacking;
    volatile LONG64 R13Signal;
    volatile LONG R13New,R13Std,R13Open,R13Escape,R13Import,R13Desc,R13Check,R13Drop;
    volatile LONG R13Num,R13Den,R13Fallback,R13Unknown,R13Wrong,R13ModeFmt,R13From0,R13Blt;
} A830_ADAPTER;
static __forceinline LONG A830SetFailure(A830_ADAPTER *a,LONG status) {
    LONG previous=InterlockedExchange(&a->Failed,status);
    if(a->Hardware.StatusBuffer.Cpu)InterlockedExchange((volatile LONG *)&((GPU_STATUS *)a->Hardware.StatusBuffer.Cpu)->Failure,status);
    return previous;
}
static __forceinline LONG A830CompareFailure(A830_ADAPTER *a,LONG status,LONG expected) {
    LONG previous=InterlockedCompareExchange(&a->Failed,status,expected);
    if(previous==expected && a->Hardware.StatusBuffer.Cpu)
        InterlockedExchange((volatile LONG *)&((GPU_STATUS *)a->Hardware.StatusBuffer.Cpu)->Failure,status);
    return previous;
}
BOOLEAN A830RotationSupported(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rotation);
static __forceinline ULONG A830PublishFence(volatile ULONG *field,ULONG fence) {
    LONG previous=InterlockedCompareExchange((volatile LONG *)field,0,0);
    while(A830FenceAfter(fence,(ULONG)previous)) {
        LONG seen=InterlockedCompareExchange((volatile LONG *)field,(LONG)fence,previous);
        if(seen==previous)return fence;
        previous=seen;
    }
    return (ULONG)previous;
}
static __forceinline VOID A830WakeDisplay(A830_ADAPTER *a) {
    if(KeGetCurrentIrql()<=DISPATCH_LEVEL)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    else KeInsertQueueDpc(&a->DisplayWake,NULL,NULL);
}
typedef struct { A830_ADAPTER *Adapter; A830_PROCESS *Process; } A830_DEVICE;
struct A830_CONTEXT { A830_ADAPTER *Adapter; PEPROCESS Process; PKEVENT Completion; GPU_BO CompletionBuffer; PVOID CompletionMap; EX_RUNDOWN_REF Jobs; LIST_ENTRY Entry; KSPIN_LOCK TokenLock; LIST_ENTRY Rendered; NPAGED_LOOKASIDE_LIST RenderPool; BOOLEAN Closing,Virtual,System; ULONG Node; ULONGLONG ClientLease; A830_PROCESS *AddressSpace; ULONGLONG PagingRoot; };
struct A830_ALLOCATION { A830_RESOURCE Resource; LIST_ENTRY Entry,ReleaseEntry; SINGLE_LIST_ENTRY AddressEntry; GPU_BO Buffer; ULONG References; ULONGLONG ReleaseFence; BOOLEAN ReleasePending; volatile LONG ScanoutReferences;D3DGPU_PHYSICAL_ADDRESS Resident;
    D3DDDI_RATIONAL ExternalRate;
    BOOLEAN ExternalPrimary;
};
NTSTATUS A830SharedCreate(A830_ALLOCATION *allocation);
VOID A830SharedDestroy(A830_ALLOCATION *allocation);
NTSTATUS APIENTRY A830Escape(HANDLE adapter,const DXGKARG_ESCAPE *args);
VOID A830FinishJob(A830_JOB *job,BOOLEAN signal);
VOID A830RecycleJob(A830_ADAPTER *adapter,A830_JOB *job);
NTSTATUS A830Prepare(PEPROCESS process,ULONGLONG lease,const GPU_SUBMIT *commands,ULONG count,A830_PREPARED **prepared);
NTSTATUS A830Issue(A830_PREPARED *prepared,PULONGLONG fence);
VOID A830ReleasePrepared(A830_PREPARED *prepared);
VOID A830Retire(A830_ADAPTER *adapter);
BOOLEAN A830InterruptComplete(PVOID context);
VOID A830DrainCompletionNotifications(A830_ADAPTER *adapter,BOOLEAN stopped);
NTSTATUS A830ContextStart(A830_CONTEXT *context,A830_CONTEXT_DATA *data);
VOID A830ContextStop(A830_CONTEXT *context);
VOID A830CancelRendered(A830_ADAPTER *adapter,const A830_DMA *token);
VOID A830CancelRenderedClient(A830_ADAPTER *adapter,PEPROCESS process,ULONGLONG lease);
VOID A830FreezeFences(A830_ADAPTER *adapter,ULONG boundaries[A830_NODE_COUNT]);
A830_JOB *A830TakePending(A830_ADAPTER *adapter);
NTSTATUS A830MemoryStart(A830_ADAPTER *adapter);
VOID A830MemoryStop(A830_ADAPTER *adapter);
NTSTATUS APIENTRY A830Query(HANDLE adapter,const DXGKARG_QUERYADAPTERINFO *args);
NTSTATUS APIENTRY A830CreateAllocation(HANDLE adapter,DXGKARG_CREATEALLOCATION *args);
NTSTATUS APIENTRY A830DestroyAllocation(HANDLE adapter,const DXGKARG_DESTROYALLOCATION *args);
NTSTATUS APIENTRY A830Paging(HANDLE adapter,DXGKARG_BUILDPAGINGBUFFER *args);
NTSTATUS A830SharedStart(A830_ADAPTER *adapter);
VOID A830SharedStop(A830_ADAPTER *adapter);
NTSTATUS A830SharedMap(A830_ADAPTER *adapter,SIZE_T page,SIZE_T count,PMDL source,ULONG offset);
NTSTATUS A830SharedUnmap(A830_ADAPTER *adapter,SIZE_T page,SIZE_T count);
NTSTATUS A830SharedRestore(A830_ADAPTER *adapter);
NTSTATUS A830PhysicalAddress(A830_ADAPTER *adapter,ULONG segment,ULONGLONG offset,PULONGLONG physical);
NTSTATUS A830SyncKernelMappings(A830_ADAPTER *adapter,A830_PROCESS *process,ULONGLONG root,BOOLEAN force);
NTSTATUS A830MapSharedCpu(A830_ADAPTER *adapter,ULONGLONG address,SIZE_T bytes,PVOID *map,PMDL *mapping);
VOID A830ReleasePaging(A830_DMA *dma);
NTSTATUS A830ResolvePaging(A830_ADAPTER *adapter,A830_DMA *dma);
NTSTATUS APIENTRY A830StandardAllocation(HANDLE adapter,DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *args);
NTSTATUS APIENTRY A830Render(HANDLE context,DXGKARG_RENDER *args);
NTSTATUS APIENTRY A830Patch(HANDLE adapter,const DXGKARG_PATCH *args);
NTSTATUS APIENTRY A830Submit(HANDLE adapter,const DXGKARG_SUBMITCOMMAND *args);
NTSTATUS APIENTRY A830SubmitVirtual(HANDLE adapter,const DXGKARG_SUBMITCOMMANDVIRTUAL *args);
VOID A830Worker(PVOID context);
BOOLEAN A830NotifyVsync(PVOID context);
NTSTATUS A830DisplayStart(A830_ADAPTER *adapter);
NTSTATUS A830DisplayLayout(const DXGK_DISPLAY_INFORMATION *display,SIZE_T *bytes);
ULONG A830RefreshRate(const A830_ADAPTER *adapter);
extern const ULONG A830RefreshRates[4];
D3DKMDT_VIDEO_SIGNAL_INFO A830SignalAtRate(const A830_ADAPTER *adapter,ULONG hz);
D3DKMDT_VIDEO_SIGNAL_INFO A830Signal(const A830_ADAPTER *adapter);
VOID A830Edid(const A830_ADAPTER *adapter,UCHAR edid[128]);
NTSTATUS A830AdapterStop(PVOID context);
VOID A830DisplayStop(A830_ADAPTER *adapter);
BOOLEAN A830DisplayWantHwScale(const A830_ADAPTER *adapter);
VOID A830DisplayDdi(DRIVER_INITIALIZATION_DATA *data);
NTSTATUS A830BridgeInitialize(PDRIVER_OBJECT object);
VOID A830BridgeDestroy(VOID);
VOID A830BridgeRemove(VOID);
VOID A830BridgeAttach(A830_ADAPTER *adapter);
VOID A830BridgeDetach(A830_ADAPTER *adapter);
VOID A830BridgeCollectShared(VOID);
BOOLEAN A830PathSupport(D3DKMDT_VIDPN_PRESENT_PATH *path,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *args);
NTSTATUS A830Map(A830_ADAPTER *adapter,GPU_BO *buffer,ULONGLONG address);
NTSTATUS A830BridgeExecute(const GPU_COMMAND *commands,ULONG count);
NTSTATUS A830BridgeMap(GPU_BO *buffer,ULONGLONG address);
NTSTATUS A830BridgeUnmap(GPU_BO *buffer);
NTSTATUS A830BridgeReset(VOID);
NTSTATUS A830BridgeCloseVideo(VOID);
VOID A830BridgeStopHardware(A830_ADAPTER *adapter);
NTSTATUS A830BridgeTimestamp(PULONGLONG counter);
#include "dpu.h"
#include "dp_bridge.h"
#include "scanout.h"
#include "gpu-scanout.h"
NTSTATUS A830BridgeReserveDisplay(PVOID adapter,GPU_BO buffers[2]);
NTSTATUS A830DisplayPower(A830_ADAPTER *adapter,ULONG uid,BOOLEAN on);
NTSTATUS A830DisplayRelease(A830_ADAPTER *adapter);
VOID A830BrightnessUpdate(A830_ADAPTER *adapter);
NTSTATUS A830PanelRefresh(ULONG hz);
NTSTATUS A830BrightnessInterface(PVOID context,PQUERY_INTERFACE query);
VOID A830BrightnessStop(A830_ADAPTER *adapter);
VOID A830ScanoutPopulateSlots(PVOID context,BOOLEAN cached);
