#include "adapter.h"
#include "dpu.h"
#include "dpu-completion.h"
VOID QcomGpuScanoutNotifyStage(PVOID context);

#define DPU_REGISTER_BYTES 0x90000u
static ULONGLONG PreciseTime(VOID) {
    ULONGLONG qpc;
    return KeQueryInterruptTimePrecise(&qpc);
}
typedef struct {
    ULONG ProofMask,Cn1Address,Cn1Vote,DispPower,DispBranches[3],HwVersion;
    ULONG SmmuId0,SmmuId1,Slots[2],Smr[2],S2cr[2],Sctlr[2],Cbar[2];
    ULONG AddedAhb;
} DPU_PLATFORM;
static DPU_PLATFORM Platform;
static PVOID PlatformAdapter;

/* ---- Erhai DPU 诊断埋点：初始失败阶段 + 硬件快照（每轮初始化/停止都刷盘）---- */
typedef struct {
    ULONG Stage,StartStage,SubStatus,ProofMask;
    ULONG Cn1Address,Cn1Vote,Ahb,Axi,DispPower,DispBranches[3],AddedAhb,HwVersion;
    ULONG SmmuId0,SmmuId1,Slots[2],Smr[2],S2cr[2],Sctlr[2],Cbar[2];
    ULONG ClockAdded,VsyncHz,Enabled,StopStage,StopStatus;
    /* 拓扑探测（Stage 12 定位用） */
    ULONG PipeCount,PipeActive,PipeFlush,CtlCount,Intfs,Mixers,Intf,PpStatus,PpMask;
    ULONG Pipe0Base,Pipe0Stride,Pipe0Offset,Pipe0Row,Pipe0Column,Pipe0Format,Pipe0Unpack;
    ULONGLONG Pipe0Addr,Pipe1Addr;
    ULONG Pipe1Base,Pipe1Stride,Pipe1Offset,Pipe1Row,Pipe1Column,Pipe1Format,Pipe1Unpack;
    ULONG CtlPipes[8],CtlIntfs[8],CtlMixers[8];
    ULONG IntfAuto,IntfTe,IntfSync,IntfIntr;
    ULONG Probe[32];
    ULONG ProbeTotal,ProbeDone,ProbeInflight,ProbeIndex,ProbeOffset,ProbeTag;
} DPU_DIAG;
static DPU_DIAG g_DpuDiag;
static VOID DpuDiagSyncPlatform(VOID) {
    g_DpuDiag.ProofMask=Platform.ProofMask;
    g_DpuDiag.Cn1Address=Platform.Cn1Address;g_DpuDiag.Cn1Vote=Platform.Cn1Vote;
    g_DpuDiag.DispPower=Platform.DispPower;
    g_DpuDiag.DispBranches[0]=Platform.DispBranches[0];
    g_DpuDiag.DispBranches[1]=Platform.DispBranches[1];
    g_DpuDiag.DispBranches[2]=Platform.DispBranches[2];
    g_DpuDiag.AddedAhb=Platform.AddedAhb;g_DpuDiag.HwVersion=Platform.HwVersion;
    g_DpuDiag.SmmuId0=Platform.SmmuId0;g_DpuDiag.SmmuId1=Platform.SmmuId1;
    g_DpuDiag.Slots[0]=Platform.Slots[0];g_DpuDiag.Slots[1]=Platform.Slots[1];
    g_DpuDiag.Smr[0]=Platform.Smr[0];g_DpuDiag.Smr[1]=Platform.Smr[1];
    g_DpuDiag.S2cr[0]=Platform.S2cr[0];g_DpuDiag.S2cr[1]=Platform.S2cr[1];
    g_DpuDiag.Sctlr[0]=Platform.Sctlr[0];g_DpuDiag.Sctlr[1]=Platform.Sctlr[1];
    g_DpuDiag.Cbar[0]=Platform.Cbar[0];g_DpuDiag.Cbar[1]=Platform.Cbar[1];
}
VOID DpuDiagFlush(NTSTATUS initStatus) {
    ULONGLONG pack[118];
    RtlZeroMemory(pack,sizeof(pack));
    DpuDiagSyncPlatform();g_DpuDiag.SubStatus=(ULONG)initStatus;
    pack[0]=(ULONGLONG)g_DpuDiag.Stage;pack[1]=(ULONGLONG)g_DpuDiag.StartStage;
    pack[2]=(ULONGLONG)g_DpuDiag.SubStatus;pack[3]=(ULONGLONG)g_DpuDiag.ProofMask;
    pack[4]=(ULONGLONG)g_DpuDiag.Cn1Address;pack[5]=(ULONGLONG)g_DpuDiag.Cn1Vote;
    pack[6]=(ULONGLONG)g_DpuDiag.Ahb;pack[7]=(ULONGLONG)g_DpuDiag.Axi;
    pack[8]=(ULONGLONG)g_DpuDiag.DispPower;
    pack[9]=(ULONGLONG)g_DpuDiag.DispBranches[0];
    pack[10]=(ULONGLONG)g_DpuDiag.DispBranches[1];
    pack[11]=(ULONGLONG)g_DpuDiag.DispBranches[2];
    pack[12]=(ULONGLONG)g_DpuDiag.AddedAhb;pack[13]=(ULONGLONG)g_DpuDiag.HwVersion;
    pack[14]=(ULONGLONG)g_DpuDiag.SmmuId0;pack[15]=(ULONGLONG)g_DpuDiag.SmmuId1;
    pack[16]=(ULONGLONG)g_DpuDiag.Slots[0];pack[17]=(ULONGLONG)g_DpuDiag.Slots[1];
    pack[18]=(ULONGLONG)g_DpuDiag.Smr[0];pack[19]=(ULONGLONG)g_DpuDiag.Smr[1];
    pack[20]=(ULONGLONG)g_DpuDiag.S2cr[0];pack[21]=(ULONGLONG)g_DpuDiag.S2cr[1];
    pack[22]=(ULONGLONG)g_DpuDiag.Sctlr[0];pack[23]=(ULONGLONG)g_DpuDiag.Sctlr[1];
    pack[24]=(ULONGLONG)g_DpuDiag.Cbar[0];pack[25]=(ULONGLONG)g_DpuDiag.Cbar[1];
    pack[26]=(ULONGLONG)g_DpuDiag.ClockAdded;pack[27]=(ULONGLONG)g_DpuDiag.VsyncHz;
    pack[28]=(ULONGLONG)g_DpuDiag.Enabled;pack[29]=(ULONGLONG)g_DpuDiag.StopStage;
    pack[30]=(ULONGLONG)g_DpuDiag.StopStatus;
    pack[31]=(ULONGLONG)g_DpuDiag.PipeCount;pack[32]=(ULONGLONG)g_DpuDiag.PipeActive;
    pack[33]=(ULONGLONG)g_DpuDiag.PipeFlush;pack[34]=(ULONGLONG)g_DpuDiag.CtlCount;
    pack[35]=(ULONGLONG)g_DpuDiag.Intfs;pack[36]=(ULONGLONG)g_DpuDiag.Mixers;
    pack[37]=(ULONGLONG)g_DpuDiag.Intf;pack[38]=(ULONGLONG)g_DpuDiag.PpStatus;
    pack[39]=(ULONGLONG)g_DpuDiag.PpMask;
    pack[40]=(ULONGLONG)g_DpuDiag.Pipe0Base;pack[41]=(ULONGLONG)g_DpuDiag.Pipe0Addr;
    pack[42]=(ULONGLONG)g_DpuDiag.Pipe0Stride;pack[43]=(ULONGLONG)g_DpuDiag.Pipe0Offset;
    pack[44]=(ULONGLONG)g_DpuDiag.Pipe0Row;pack[45]=(ULONGLONG)g_DpuDiag.Pipe0Column;
    pack[46]=(ULONGLONG)g_DpuDiag.Pipe0Format;pack[47]=(ULONGLONG)g_DpuDiag.Pipe0Unpack;
    pack[48]=(ULONGLONG)g_DpuDiag.Pipe1Base;pack[49]=(ULONGLONG)g_DpuDiag.Pipe1Addr;
    pack[50]=(ULONGLONG)g_DpuDiag.Pipe1Stride;pack[51]=(ULONGLONG)g_DpuDiag.Pipe1Offset;
    pack[52]=(ULONGLONG)g_DpuDiag.Pipe1Row;pack[53]=(ULONGLONG)g_DpuDiag.Pipe1Column;
    pack[54]=(ULONGLONG)g_DpuDiag.Pipe1Format;pack[55]=(ULONGLONG)g_DpuDiag.Pipe1Unpack;
    for(ULONG i=0;i<8;i++) {
        pack[56+i]=(ULONGLONG)g_DpuDiag.CtlPipes[i];
        pack[64+i]=(ULONGLONG)g_DpuDiag.CtlIntfs[i];
        pack[72+i]=(ULONGLONG)g_DpuDiag.CtlMixers[i];
    }
    pack[76]=(ULONGLONG)g_DpuDiag.IntfAuto;pack[77]=(ULONGLONG)g_DpuDiag.IntfTe;
    pack[78]=(ULONGLONG)g_DpuDiag.IntfSync;pack[79]=(ULONGLONG)g_DpuDiag.IntfIntr;
    for(ULONG i=0;i<32;i++)pack[80+i]=(ULONGLONG)g_DpuDiag.Probe[i];
    pack[112]=(ULONGLONG)g_DpuDiag.ProbeTotal;pack[113]=(ULONGLONG)g_DpuDiag.ProbeDone;
    pack[114]=(ULONGLONG)g_DpuDiag.ProbeInflight;pack[115]=(ULONGLONG)g_DpuDiag.ProbeIndex;
    pack[116]=(ULONGLONG)g_DpuDiag.ProbeOffset;pack[117]=(ULONGLONG)g_DpuDiag.ProbeTag;
    /* 用 ZwSetValueKey + ZwFlushKey 强制同步落盘：后续阶段若遭硬件看门狗硬复位，
       注册表延迟刷盘会丢失诊断，所以这里必须 flush。 */
    {
        UNICODE_STRING path,name;
        OBJECT_ATTRIBUTES attributes;
        HANDLE key=NULL;
        RtlInitUnicodeString(&path,L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
        InitializeObjectAttributes(&attributes,&path,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
        if(NT_SUCCESS(ZwOpenKey(&key,KEY_SET_VALUE,&attributes))) {
            RtlInitUnicodeString(&name,L"ErhaiDpuDiag");
            if(NT_SUCCESS(ZwSetValueKey(key,&name,0,REG_BINARY,pack,(ULONG)sizeof(pack))))ZwFlushKey(key);
            ZwClose(key);
        }
    }
}
VOID DpuDiagFlushStop(NTSTATUS stopStatus) {
    ULONG saved=g_DpuDiag.SubStatus;
    g_DpuDiag.StopStatus=(ULONG)stopStatus;
    DpuDiagFlush((NTSTATUS)saved);
    g_DpuDiag.SubStatus=saved;
}
static VOID DpuProbeRun(PVOID context,const ULONG *offsets,const ULONG *tags,ULONG total);
#define DPU_PREP_FAIL(stg,st) do{g_DpuDiag.Stage=(stg);DpuDiagFlush(st);return (st);}while(0)
#define DPU_START_FAIL(stg,st) do{g_DpuDiag.StartStage=(stg);status=(st);goto failed;}while(0)
static NTSTATUS WaitBranch(PUCHAR mapping,ULONG offset,PULONG observed) {
    ULONGLONG end=KeQueryInterruptTime()+20000;
    do {
        ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+offset));*observed=value;
        if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;

        if((value&1) && (!(value&0x80000000u) || ((value>>28)&7u)==2))return STATUS_SUCCESS;
        KeStallExecutionProcessor(10);
    } while(KeQueryInterruptTime()<end);
    return STATUS_IO_TIMEOUT;
}
static NTSTATUS RestoreAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || !Platform.AddedAhb)return STATUS_SUCCESS;
    PHYSICAL_ADDRESS p;p.QuadPart=0xaf08000;
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
    if(value==MAXULONG){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
    if(Platform.AddedAhb&1) {

        WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value&~1u);KeMemoryBarrier();
        value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
        if(value==MAXULONG || (value&1)){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
        Platform.DispBranches[0]=value;Platform.ProofMask&=~4u;Platform.AddedAhb&=~1u;
    }
    MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_SUCCESS;
}
static NTSTATUS EnableAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || (Platform.ProofMask&3)!=3 || A830DpuEnabled(a))return STATUS_DEVICE_NOT_READY;
    KeMemoryBarrier();
    PHYSICAL_ADDRESS p;p.QuadPart=0xaf08000;
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
    if(value==MAXULONG){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
    if(!(value&1)) {

        Platform.AddedAhb|=1;KeMemoryBarrier();
        WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value|1);KeMemoryBarrier();
    }
    NTSTATUS status=WaitBranch(mapping,0xb0,&Platform.DispBranches[0]);
    MmUnmapIoSpace(mapping,PAGE_SIZE);
    if(NT_SUCCESS(status))Platform.ProofMask|=4;
    else {
        Platform.ProofMask&=~4u;
        NTSTATUS restored=RestoreAhb(a);if(!NT_SUCCESS(restored))return restored;
    }
    return status;
}
static BOOLEAN TranslationProved(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || (Platform.ProofMask&0x1ff)!=0x1ff)return FALSE;
    if(!(Platform.DispPower&(1u<<16)) || !Platform.HwVersion)return FALSE;
    for(ULONG i=0;i<3;i++)if(!(Platform.DispBranches[i]&1))return FALSE;
    for(ULONG i=0;i<2;i++) {
        ULONG smr=Platform.Smr[i],mask=(smr>>16)&0x7fffu;
        if(!(smr&0x80000000u) || (mask!=0 && mask!=2) ||
           (((smr&0xffffu)&~mask)!=0x800u && ((smr&0xffffu)&~mask)!=0x802u))return FALSE;
        ULONG type=(Platform.S2cr[i]>>16)&3u;
        if(type==1)continue;
        if(type || !(Platform.ProofMask&(0x200u<<i)) || !(Platform.ProofMask&(0x800u<<i)) ||
           (Platform.Sctlr[i]&1) || ((Platform.Cbar[i]>>16)&3u)!=1)return FALSE;
    }
    return TRUE;
}
static NTSTATUS ReadPlatform(ULONGLONG physical,PULONG value) {
    KeMemoryBarrier();
    PHYSICAL_ADDRESS p;p.QuadPart=(LONGLONG)(physical&~(ULONGLONG)(PAGE_SIZE-1));
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READONLY|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    *value=READ_REGISTER_ULONG((PULONG)(mapping+(ULONG)(physical&(PAGE_SIZE-1))));
    MmUnmapIoSpace(mapping,PAGE_SIZE);
    return *value==MAXULONG?STATUS_IO_DEVICE_ERROR:STATUS_SUCCESS;
}
static NTSTATUS PreparePlatform(A830_ADAPTER *a) {
    RtlZeroMemory(&Platform,sizeof(Platform));PlatformAdapter=a;
    RtlZeroMemory(&g_DpuDiag,sizeof(g_DpuDiag));
    GPU *g=&a->Hardware;ULONG aux=0,length=0;
    NTSTATUS status=GpuDb(g,"CN1",&Platform.Cn1Address,&aux,&length);
    if(!NT_SUCCESS(status))DPU_PREP_FAIL(1,status);
    if(length<8 || (aux&3) || aux>0x20000-8)DPU_PREP_FAIL(2,STATUS_DEVICE_CONFIGURATION_ERROR);
    ULONG unit=GpuRead(g->Db,aux),width=GpuRead(g->Db,aux+4)&0xffffu;
    if(!unit || !width)DPU_PREP_FAIL(3,STATUS_DEVICE_CONFIGURATION_ERROR);
    ULONGLONG scaled=((ULONGLONG)57000*width/4)*1000;
    ULONGLONG vote=scaled/unit;if(scaled && !vote)vote=1;
    if(vote>0x3fff)DPU_PREP_FAIL(4,STATUS_INTEGER_OVERFLOW);
    Platform.Cn1Vote=0x60000000u|(ULONG)vote;
    status=GpuRscWrite(g,Platform.Cn1Address,Platform.Cn1Vote);
    if(!NT_SUCCESS(status))DPU_PREP_FAIL(5,status);
    Platform.ProofMask=1;
    ULONG ahb=GpuRead(g->Gcc,0x27004),axi=GpuRead(g->Gcc,0x27008);
    g_DpuDiag.Ahb=ahb;g_DpuDiag.Axi=axi;
    if(ahb==MAXULONG || axi==MAXULONG || !(ahb&1) || !(axi&1))DPU_PREP_FAIL(6,STATUS_DEVICE_NOT_READY);
    status=ReadPlatform(0xaf09004,&Platform.DispPower);
    if(!NT_SUCCESS(status))DPU_PREP_FAIL(7,status);
    if(!(Platform.DispPower&(1u<<16)))DPU_PREP_FAIL(8,STATUS_DEVICE_NOT_READY);
    Platform.ProofMask|=2;
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    for(ULONG i=0;i<RTL_NUMBER_OF(branches);i++) {
        status=ReadPlatform(0xaf00000ULL+branches[i],Platform.DispBranches+i);
        if(!NT_SUCCESS(status))DPU_PREP_FAIL(9,status);
        if(Platform.DispBranches[i]&1)Platform.ProofMask|=4u<<i;
    }
    if(!(Platform.DispBranches[0]&1)){status=EnableAhb(a);if(!NT_SUCCESS(status))DPU_PREP_FAIL(10,status);}
    g_DpuDiag.DispBranches[0]=Platform.DispBranches[0];
    g_DpuDiag.DispBranches[1]=Platform.DispBranches[1];
    g_DpuDiag.DispBranches[2]=Platform.DispBranches[2];
    if((Platform.ProofMask&0x1f)!=0x1f)DPU_PREP_FAIL(11,STATUS_DEVICE_NOT_READY);
    status=ReadPlatform(0xae00000,&Platform.HwVersion);
    if(!NT_SUCCESS(status))DPU_PREP_FAIL(12,status);
    if(!Platform.HwVersion)DPU_PREP_FAIL(13,STATUS_DEVICE_NOT_READY);
    Platform.ProofMask|=0x20;
    status=ReadPlatform(0x15000020,&Platform.SmmuId0);
    if(NT_SUCCESS(status))status=ReadPlatform(0x15000024,&Platform.SmmuId1);
    if(!NT_SUCCESS(status))DPU_PREP_FAIL(14,status);
    if(!(Platform.SmmuId0&(1u<<27)) || !(Platform.SmmuId0&255))DPU_PREP_FAIL(15,STATUS_DEVICE_CONFIGURATION_ERROR);
    Platform.ProofMask|=0xc0;Platform.Slots[0]=Platform.Slots[1]=MAXULONG;
    for(ULONG slot=0;slot<min(Platform.SmmuId0&255u,128u);slot++) {
        ULONG smr=0;status=ReadPlatform(0x15000800ULL+slot*4,&smr);
        if(!NT_SUCCESS(status))DPU_PREP_FAIL(16,status);
        if(!(smr&0x80000000u))continue;
        ULONG mask=(smr>>16)&0x7fffu;
        for(ULONG i=0;i<2;i++) {
            if(((smr^(0x800u+i*2))&0xffffu&~mask)!=0)continue;
            if(Platform.Slots[i]!=MAXULONG)DPU_PREP_FAIL(17,STATUS_DEVICE_CONFIGURATION_ERROR);
            Platform.Slots[i]=slot;Platform.Smr[i]=smr;
            status=ReadPlatform(0x15000c00ULL+slot*4,Platform.S2cr+i);
            if(!NT_SUCCESS(status))DPU_PREP_FAIL(18,status);
        }
    }
    if(Platform.Slots[0]==MAXULONG || Platform.Slots[1]==MAXULONG)DPU_PREP_FAIL(19,STATUS_NOT_FOUND);
    Platform.ProofMask|=0x100;
    for(ULONG i=0;i<2;i++) {
        ULONG bank=Platform.S2cr[i]&255u,shift=(Platform.SmmuId1&0x80000000u)?16u:12u;
        ULONG pages=1u<<(((Platform.SmmuId1>>28)&7u)+1);
        ULONGLONG offset=(ULONGLONG)(pages+bank)<<shift;
        if(bank>=(Platform.SmmuId1&255u) || offset>=0x100000)DPU_PREP_FAIL(20,STATUS_DEVICE_CONFIGURATION_ERROR);
        status=ReadPlatform(0x15000000+offset,Platform.Sctlr+i);
        if(NT_SUCCESS(status))status=ReadPlatform(0x15000000+(1ULL<<shift)+bank*4,Platform.Cbar+i);
        if(!NT_SUCCESS(status))DPU_PREP_FAIL(21,status);
        Platform.ProofMask|=(0x200u<<i)|(0x800u<<i);
    }
    if(!TranslationProved(a))DPU_PREP_FAIL(22,STATUS_NOT_SUPPORTED);
    g_DpuDiag.Stage=23;return STATUS_SUCCESS;
}

typedef struct { ULONG Base,Flush,Active; } DPU_PIPE_DESCRIPTION;
static const DPU_PIPE_DESCRIPTION PipeDescriptions[]={
    {0x4000,1u<<0,1u<<16},{0x6000,1u<<1,1u<<17},
    {0x8000,1u<<2,1u<<18},{0xa000,1u<<18,1u<<19},
    {0x24000,1u<<11,1u<<0},{0x26000,1u<<12,1u<<1},
    {0x28000,1u<<24,1u<<2},{0x2a000,1u<<25,1u<<3},
    {0x2c000,1u<<13,1u<<4},{0x2e000,1u<<14,1u<<5}
};
typedef struct {
    ULONG Base,OriginalAddress,OriginalStride,Row,Column,OffsetPitch,Offset,OriginalFormat,OriginalUnpack,OriginalColor[11],Format;
    BOOLEAN Hdr;
    /* QSEED4 四路分屏无黑边硬件缩放基线 */
    ULONG ScaleSaved[25];
    ULONG PanelX,PanelY,PanelW,PanelH;
} DPU_PIPE;
typedef struct { ULONG Base,Mask; } DPU_CTL;
typedef struct {
    BOOLEAN Active;
    ULONG SrcX,SrcY,OutX,OutY,W,H;
} DPU_CURSOR_HALF;
typedef struct {
    A830_ADAPTER *Adapter;
    PUCHAR Registers,Smmu,Gcc,Dispcc;
    PUCHAR Dsi[2];
    ULONG ClockAdded;
    PEX_TIMER Timer;
    DPU_PIPE Pipes[10];ULONG PipeCount;
    DPU_CTL Ctls[6];ULONG CtlCount;
    ULONG Intf,AutoRefresh;
    BOOLEAN VideoDfps;
    BOOLEAN Restored;
    BOOLEAN ScaleReady;
    ULONG ActiveSrcW,ActiveSrcH;
    ULONG PendingSrcW,PendingSrcH;
    ULONG TransactionSrcW,TransactionSrcH;
    /* DPU 12.0 DMA4/DMA5 Stage 6 硬件光标状态 */
    BOOLEAN CursorReady;
    BOOLEAN CursorHasShape;
    GPU_BO CursorBuf[2];
    ULONG CursorUbwcStatic,CursorFetchCfg,CursorQosCtrl;
    ULONG CursorActiveIdx,CursorW,CursorH,CursorPitch;
    LONG CursorHotX,CursorHotY,CursorX,CursorY;
    BOOLEAN CursorVisible;
    volatile LONG CursorDirty;
    DPU_CURSOR_HALF CursorHw[2];
    ULONG TransactionFlushMask;
    BOOLEAN TransactionHasFlip;
    volatile LONG Stopping,Enabled,Vsync;
    volatile LONG64 Queued,Applied;
    ULONGLONG PendingAddress;
    ULONGLONG PendingPresentId;
    ULONG PendingPitch,PendingFormat;BOOLEAN PendingHdr;
    volatile LONG64 OwnershipSequence;
    volatile LONG64 PendingPhysical,ActivePhysical;
    volatile LONG64 TransactionPhysical;
    LONG64 TransactionSequence;
    ULONGLONG TransactionAddress;
    ULONGLONG TransactionPresentId;
    ULONG TransactionPitch,TransactionFrame,TransactionState,TransactionSync,TransactionAuto,PpMask,TransactionFormat;
    BOOLEAN TransactionHdr;
    BOOLEAN TransactionGated;
    volatile LONG Kick;
    volatile LONG WakeNeeded;
    ULONG Line;
    ULONGLONG LastEdge,LastSample,EdgeError,Period,TimerLate,PollBegin,PollDue,LineTime,TransactionWait;
    volatile LONG Changing;
    ULONG VsyncHz;
    ULONG SavedSync,SavedAuto;
    BOOLEAN VideoMode;
    ULONG LastFrame;
    volatile LONG64 StatFlips,StatFlipsDone,StatQueueCount;
    ULONGLONG RuntimeFlushTime;
    /* 双链路 DSI 面板真休眠 / 停双 INTF 状态与诊断 */
    volatile LONG PanelSleeping;
    BOOLEAN PanelDcsAsleep;
    BOOLEAN PanelEnginesStopped;
    ULONG SavedCtlTop,SavedCtlLayerActive,SavedCtlIntfActive,SavedCtlIntfMaster;
    ULONG SavedIntfConfig[2],SavedIntfProgFetch[2];
    ULONG SavedDsiCtrl[2],SavedDsiClkCtrl[2];
    ULONG PanelOffCount,PanelOnCount,PanelFailCount,PanelLastStep,PanelLastErr;
} A830_DPU;

static VOID DpuProbeRun(PVOID context,const ULONG *offsets,const ULONG *tags,ULONG total) {
    A830_DPU *d=context;
    if(!d || !d->Registers || KeGetCurrentIrql()!=PASSIVE_LEVEL)return;
    g_DpuDiag.ProbeTotal=total;
    for(ULONG i=0;i<total;i++) {
        g_DpuDiag.ProbeInflight=1;g_DpuDiag.ProbeIndex=i;
        g_DpuDiag.ProbeOffset=offsets[i];g_DpuDiag.ProbeTag=tags[i];
        DpuDiagFlush((NTSTATUS)g_DpuDiag.SubStatus);        /* 读前落盘 */
        KeMemoryBarrier();
        ULONG val=READ_REGISTER_ULONG((PULONG)(d->Registers+offsets[i]));
        KeMemoryBarrier();
        if(i<32)g_DpuDiag.Probe[i]=val;
        g_DpuDiag.ProbeDone=i+1;g_DpuDiag.ProbeInflight=0;
        DpuDiagFlush((NTSTATUS)g_DpuDiag.SubStatus);        /* 读后落盘 */
    }
}
static ULONGLONG PollStep(A830_DPU *d){return min(max(max(d->Period/128,d->EdgeError/4),500ULL),1000ULL);}
static BOOLEAN AdvanceTransaction(PVOID context);
static VOID SampleEdge(A830_DPU *d,ULONGLONG now) {
    if(d->LastEdge) {
        ULONGLONG elapsed=now-d->LastEdge;
        if(elapsed>=d->Period*16 && elapsed<=d->Period*128) {
            ULONGLONG frames=(elapsed+d->Period/2)/d->Period;
            d->Period=(d->Period*3+elapsed/frames)/4;
        }
    }
    d->LastEdge=now;
}
static VOID SetPoll(A830_DPU *d,ULONGLONG due) {
    if(d->Stopping || d->Changing || ReadAcquire(&d->PanelSleeping) || !d->Enabled || d->TransactionState==4 || !d->Timer)return;
    if(d->PollDue && d->PollDue<=due)return;
    ULONGLONG now=PreciseTime();d->PollDue=due;
    EXT_SET_PARAMETERS params;ExInitializeSetTimerParameters(&params);params.NoWakeTolerance=0;
    ExSetTimer(d->Timer,due>now?-(LONGLONG)(due-now):-1,0,&params);
}
VOID A830DpuWork(A830_ADAPTER *a) {
    BOOLEAN wake=FALSE;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    if(d && d->Enabled && !d->Stopping && !ReadAcquire(&d->PanelSleeping) && d->TransactionState!=4 && InterlockedExchange(&d->Kick,0)) {
        BOOLEAN result=FALSE;
        NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,AdvanceTransaction,d,0,&result);
        if(!NT_SUCCESS(status))A830SetFailure(a,status);
        if(d->Vsync || d->TransactionState || ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied) || ReadAcquire(&d->CursorDirty))
            SetPoll(d,PreciseTime()+2000);
    }
    if(d)wake=InterlockedExchange(&d->WakeNeeded,0)!=0;
    KeReleaseSpinLock(&a->QueueLock,old);
    if(wake)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
}
VOID A830DpuFlushRuntimeStats(A830_ADAPTER *a) {
    if(!a || KeGetCurrentIrql()!=PASSIVE_LEVEL)return;
    BOOLEAN flushStats=FALSE;
    ULONGLONG rt[10]={0};
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    if(d && d->Enabled && !d->Stopping) {
        ULONGLONG now=KeQueryInterruptTime();
        if(now-d->RuntimeFlushTime>20000000ULL) {
            d->RuntimeFlushTime=now;
            rt[0]=(ULONGLONG)ReadAcquire64(&d->StatFlips);
            rt[1]=(ULONGLONG)ReadAcquire64(&d->StatFlipsDone);
            rt[2]=(ULONGLONG)ReadAcquire64(&d->StatQueueCount);
            rt[3]=(ULONGLONG)InterlockedCompareExchange64(&a->StatTickCount,0,0);
            rt[4]=(ULONGLONG)InterlockedCompareExchange64(&a->StatNotifyCount,0,0);
            rt[5]=(ULONGLONG)d->LastFrame;
            rt[6]=(ULONGLONG)ReadAcquire64(&d->ActivePhysical);
            rt[7]=(ULONGLONG)d->TransactionState;
            rt[8]=d->Period;
            rt[9]=now;
            flushStats=TRUE;
        }
    }
    KeReleaseSpinLock(&a->QueueLock,old);
    if(flushStats)
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiDpuRuntime",REG_BINARY,rt,sizeof(rt));
}

static NTSTATUS Clocks(A830_DPU *d) {
    PHYSICAL_ADDRESS p;p.QuadPart=0x100000;
    d->Gcc=MmMapIoSpaceEx(p,0x30000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!d->Gcc)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG axi=READ_REGISTER_ULONG((PULONG)(d->Gcc+0x27008));
    if(axi==MAXULONG || !(axi&1))return STATUS_NOT_SUPPORTED;
    ULONG ahb=READ_REGISTER_ULONG((PULONG)(d->Gcc+0x27004));
    if(ahb==MAXULONG)return STATUS_NOT_SUPPORTED;
    if(!(ahb&1)){WRITE_REGISTER_ULONG((PULONG)(d->Gcc+0x27004),ahb|1);d->ClockAdded|=1;}
    NTSTATUS status=(ahb&2)?STATUS_SUCCESS:GpuPoll(d->Gcc,0x27004,0x80000000u,0,2000);
    if(!NT_SUCCESS(status))return status;
    p.QuadPart=0xaf00000;
    d->Dispcc=MmMapIoSpaceEx(p,0x20000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!d->Dispcc)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG domain=READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x9004));
    if(domain==MAXULONG || !(domain&(1u<<16)))return STATUS_NOT_SUPPORTED;
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    for(ULONG i=0;i<RTL_NUMBER_OF(branches);i++) {
        ULONG value=READ_REGISTER_ULONG((PULONG)(d->Dispcc+branches[i]));
        if(value==MAXULONG)return STATUS_NOT_SUPPORTED;
        if(!(value&1)) {
            WRITE_REGISTER_ULONG((PULONG)(d->Dispcc+branches[i]),value|1);
            d->ClockAdded|=2u<<i;
        }
        status=GpuPoll(d->Dispcc,branches[i],0x80000000u,0,2000);
        if(!NT_SUCCESS(status))return status;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS ReleaseClocks(A830_DPU *d) {
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    if(d->Dispcc) {
        for(LONG i=RTL_NUMBER_OF(branches)-1;i>=0;i--)if(d->ClockAdded&(2u<<i)) {
            PULONG reg=(PULONG)(d->Dispcc+branches[i]);
            ULONG value=READ_REGISTER_ULONG(reg);if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;
            WRITE_REGISTER_ULONG(reg,value&~1u);KeMemoryBarrier();value=READ_REGISTER_ULONG(reg);
            if(value==MAXULONG || (value&1))return STATUS_IO_DEVICE_ERROR;
            d->ClockAdded&=~(2u<<i);
            if(PlatformAdapter==d->Adapter) {
                Platform.DispBranches[i]=value;Platform.ProofMask&=~(4u<<i);
            }
        }
        MmUnmapIoSpace(d->Dispcc,0x20000);d->Dispcc=NULL;
    }
    if(d->Gcc) {
        if(d->ClockAdded&1) {
            PULONG reg=(PULONG)(d->Gcc+0x27004);
            ULONG value=READ_REGISTER_ULONG(reg);if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;
            WRITE_REGISTER_ULONG(reg,value&~1u);KeMemoryBarrier();value=READ_REGISTER_ULONG(reg);
            if(value==MAXULONG || (value&1))return STATUS_IO_DEVICE_ERROR;
            d->ClockAdded&=~1u;
        }
        MmUnmapIoSpace(d->Gcc,0x30000);d->Gcc=NULL;
    }
    return STATUS_SUCCESS;
}
static ULONG Read(A830_DPU *d,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(d->Registers+offset));
}
static VOID Write(A830_DPU *d,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(d->Registers+offset),value);
}
typedef struct {A830_DPU *Dpu;ULONG Sync,Auto,Hz;NTSTATUS Status;BOOLEAN Resume;} REFRESH_ACCESS;
typedef struct {ULONG Hz,Hpw,Hbp,Hfp,Vpw,Vbp,Vfp;} DPU_VIDEO_DFPS;
static const DPU_VIDEO_DFPS VideoDfpsModes[]={
    {120,32, 64, 50,2,230,  26},
    {144,16, 20, 34,2, 52,  26},
    { 90,80,160,210,2, 52,  26},
    { 60,32, 64, 50,2,230,2684}
};
static const DPU_VIDEO_DFPS *FindVideoDfps(ULONG hz) {
    for(ULONG i=0;i<RTL_NUMBER_OF(VideoDfpsModes);i++)if(VideoDfpsModes[i].Hz==hz)return &VideoDfpsModes[i];
    return NULL;
}
typedef struct {A830_DPU *Dpu;const DPU_VIDEO_DFPS *Mode;BOOLEAN Finish;} VIDEO_REFRESH_ACCESS;
static BOOLEAN VideoRefreshAccess(PVOID context) {
    VIDEO_REFRESH_ACCESS *r=context;A830_DPU *d=r->Dpu;
    if(!r->Finish) {
        const DPU_VIDEO_DFPS *m=r->Mode;
        const ULONG pclk=566,half_pclk=283,v_act=2400;
        ULONG h_tot=pclk+m->Hpw+m->Hbp+m->Hfp;
        ULONG v_tot=v_act+m->Vpw+m->Vbp+m->Vfp;
        ULONG h_start=m->Hpw+m->Hbp;
        ULONG v_start=m->Vpw+m->Vbp;
        ULONG v_end_l=v_start+v_act;
        ULONG pfetch=(v_tot-25)*h_tot+1;
        WRITE_REGISTER_ULONG((PULONG)(d->Dsi[0]+0x1e8),1);
        WRITE_REGISTER_ULONG((PULONG)(d->Dsi[1]+0x1e8),1);
        for(ULONG i=0;i<2;i++) {
            ULONG base=0x35000+i*0x1000;
            Write(d,base+0x008,(h_tot<<16)|m->Hpw);
            Write(d,base+0x00c,v_tot*h_tot);
            Write(d,base+0x014,m->Vpw*h_tot);
            Write(d,base+0x01c,v_start*h_tot);
            Write(d,base+0x024,v_end_l*h_tot-1);
            Write(d,base+0x03c,((h_start+pclk-1)<<16)|h_start);
            Write(d,base+0x064,((h_start+half_pclk-1)<<16)|h_start);
            Write(d,base+0x170,pfetch);
        }
        for(ULONG i=0;i<2;i++) {
            PUCHAR dsi=d->Dsi[i];
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x024),((h_start+pclk)<<16)|h_start);
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x028),(v_end_l<<16)|v_start);
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x02c),((v_tot-1)<<16)|(h_tot-1));
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x030),(m->Hpw<<16));
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x034),0);
            WRITE_REGISTER_ULONG((PULONG)(dsi+0x038),(m->Vpw<<16));
        }
        KeMemoryBarrier();
        Write(d,d->Ctls[0].Base+0x110,0x6);
        Write(d,d->Ctls[0].Base+0x018,0x80000000u);
        WRITE_REGISTER_ULONG((PULONG)(d->Dsi[0]+0x1e4),1);
        WRITE_REGISTER_ULONG((PULONG)(d->Dsi[1]+0x1e4),1);
        KeMemoryBarrier();
    } else {
        d->Period=10000000ULL/r->Mode->Hz;
        InterlockedExchange(&d->Adapter->RefreshRate,r->Mode->Hz);
        d->LastFrame=Read(d,d->Intf+0xac);
        d->LastEdge=d->LastSample=0;
        InterlockedExchange(&d->Changing,0);
        SetPoll(d,PreciseTime()+10000);
    }
    return TRUE;
}
static BOOLEAN RefreshAccess(PVOID context) {
    REFRESH_ACCESS *r=context;A830_DPU *d=r->Dpu;
    if(!r->Resume) {
        r->Sync=Read(d,d->Intf+0x288);r->Auto=Read(d,d->Intf+0x2b4);
        if(!A830DpuTimingValid(r->Sync,r->Auto)){r->Status=STATUS_DEVICE_NOT_READY;return FALSE;}
        Write(d,d->Intf+0x288,r->Sync&~(1u<<20));Write(d,d->Intf+0x2b4,r->Auto&~(1u<<31));
    } else {
        if(NT_SUCCESS(r->Status)) {
            r->Sync=(r->Sync&~0x7ffffu)|(d->VsyncHz/((d->Adapter->DisplayInfo.Height+102)*r->Hz));
            d->Period=10000000ULL/r->Hz;InterlockedExchange(&d->Adapter->RefreshRate,r->Hz);
        }
        Write(d,d->Intf+0x2b4,r->Auto);Write(d,d->Intf+0x288,r->Sync);
        d->SavedSync=r->Sync;d->SavedAuto=r->Auto;
        d->AutoRefresh=r->Auto&(1u<<31);d->LastEdge=d->LastSample=0;
        InterlockedExchange(&d->Changing,0);SetPoll(d,PreciseTime()+10000);
    }
    KeMemoryBarrier();return TRUE;
}
NTSTATUS A830DpuSetRefresh(PVOID context,ULONG hz) {
    A830_ADAPTER *a=context;
    if(hz!=60 && hz!=72 && hz!=90 && hz!=120 && hz!=144)return STATUS_INVALID_PARAMETER;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&a->DisplayPowerLock,Executive,KernelMode,FALSE,NULL);
    A830_DPU *d=NULL;KIRQL old;NTSTATUS status=STATUS_DEVICE_BUSY;
    ULONGLONG end=PreciseTime()+2000000;LARGE_INTEGER delay;delay.QuadPart=-10000;
    do {
        KeAcquireSpinLock(&a->QueueLock,&old);d=a->Dpu;
        if(!d || !d->Enabled || d->Stopping || ReadAcquire(&d->PanelSleeping) || (!d->VsyncHz && !d->VideoDfps)){status=hz==120?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;d=NULL;}
        else if(A830RefreshRate(a)==hz){status=STATUS_SUCCESS;d=NULL;}
        else if(d->VideoDfps && !FindVideoDfps(hz)){status=STATUS_NOT_SUPPORTED;d=NULL;}
        else if(!d->Changing && (!d->TransactionState || d->TransactionState==4)) {
            InterlockedExchange(&d->Changing,1);status=STATUS_SUCCESS;
        } else {d=NULL;status=STATUS_DEVICE_BUSY;}
        KeReleaseSpinLock(&a->QueueLock,old);
        if(status!=STATUS_DEVICE_BUSY)break;
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
    } while(PreciseTime()<end);
    if(d) {
        if(d->VideoDfps) {
            const DPU_VIDEO_DFPS *mode=FindVideoDfps(hz);
            ULONGLONG waitEnd=PreciseTime()+300000;
            while(PreciseTime()<waitEnd) {
                ULONG line=Read(d,d->Intf+0x0b0)&0xffffu;
                if(line>=200 && line<=1600)break;
                KeStallExecutionProcessor(20);
            }
            VIDEO_REFRESH_ACCESS vr={d,mode,FALSE};BOOLEAN result=FALSE;
            KeAcquireSpinLock(&a->QueueLock,&old);
            status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,VideoRefreshAccess,&vr,0,&result);
            KeReleaseSpinLock(&a->QueueLock,old);
            if(NT_SUCCESS(status)) {
                waitEnd=PreciseTime()+500000;
                LARGE_INTEGER pause;pause.QuadPart=-5000;
                while(PreciseTime()<waitEnd &&
                      ((Read(d,d->Ctls[0].Base+0x18)&0x80000000u) ||
                       (READ_REGISTER_ULONG((PULONG)(d->Dsi[0]+0x1e4))&1u))) {
                    KeDelayExecutionThread(KernelMode,FALSE,&pause);
                }
            }
            vr.Finish=TRUE;
            KeAcquireSpinLock(&a->QueueLock,&old);
            if(NT_SUCCESS(status)) {
                NTSTATUS fin=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,VideoRefreshAccess,&vr,0,&result);
                if(!NT_SUCCESS(fin))status=fin;
            } else InterlockedExchange(&d->Changing,0);
            KeReleaseSpinLock(&a->QueueLock,old);
            A830WakeDisplay(a);
            KeReleaseMutex(&a->DisplayPowerLock,FALSE);return status;
        }
        ULONG previous=A830RefreshRate(a);
        REFRESH_ACCESS r={0};r.Dpu=d;r.Hz=hz;BOOLEAN result=FALSE;
        KeAcquireSpinLock(&a->QueueLock,&old);
        status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,RefreshAccess,&r,0,&result);
        KeReleaseSpinLock(&a->QueueLock,old);
        if(NT_SUCCESS(status) && !result)status=NT_SUCCESS(r.Status)?STATUS_DEVICE_NOT_READY:r.Status;
        if(NT_SUCCESS(status)) {
            end=PreciseTime()+2000000;
            while((Read(d,d->Intf+0x2b0)&0xffffu)>0 && (Read(d,d->Intf+0x2b0)&0xffffu)<a->DisplayInfo.Height && PreciseTime()<end)
                KeDelayExecutionThread(KernelMode,FALSE,&delay);
            if(PreciseTime()>=end)status=STATUS_IO_TIMEOUT;
            else {
                status=A830PanelRefresh(hz);
                if(!NT_SUCCESS(status)) {
                    NTSTATUS restored=A830PanelRefresh(previous);
                    if(!NT_SUCCESS(restored)){A830SetFailure(a,restored);status=restored;}
                }
            }
            r.Status=status;r.Resume=TRUE;
            KeAcquireSpinLock(&a->QueueLock,&old);
            NTSTATUS resumed=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,RefreshAccess,&r,0,&result);
            KeReleaseSpinLock(&a->QueueLock,old);if(!NT_SUCCESS(resumed))status=resumed;
        } else InterlockedExchange(&d->Changing,0);
        A830WakeDisplay(a);
    }
    KeReleaseMutex(&a->DisplayPowerLock,FALSE);return status;
}
BOOLEAN A830DpuCanRefresh(PVOID context) {
    A830_ADAPTER *a=context;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    BOOLEAN ready=d && d->Enabled && !d->Stopping && (d->VsyncHz || d->VideoDfps);
    KeReleaseSpinLock(&a->QueueLock,old);return ready;
}
static ULONG TxFrame(A830_DPU *d) {return Read(d,d->Intf+0xac);}
static VOID RecoverTiming(A830_DPU *d) {
    /* Never turn an unreadable/temporarily disabled interface snapshot into
       the settings that a later flip restores. Use only validated settings
       from this interface; do not touch a powered-off panel or display domain. */
    ULONG te=Read(d,d->Intf+0x284),domain=READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x9004));
    if(!A830DpuTimingValid(d->SavedSync,d->SavedAuto) || !d->Adapter->PanelOn ||
       !d->Adapter->AdapterOn || !d->Adapter->MonitorOn || te==MAXULONG || domain==MAXULONG ||
       !(te&1) || !(domain&(1u<<16)))return;
    ULONG frame=TxFrame(d);
    Write(d,d->Intf+0x2b4,d->SavedAuto);Write(d,d->Intf+0x288,d->SavedSync);KeMemoryBarrier();
    if(!A830DpuTimingValid(Read(d,d->Intf+0x288),Read(d,d->Intf+0x2b4)))return;
    if(d->TransactionState==2)d->TransactionFrame=frame;
}
/* ===== QSEED4 四路分屏共享相位无黑边硬件缩放 (SM8750 DPU 12.0, 0x3004) ===== */
static const ULONG kQseedRegs[25]={
    0x000,0x008,0x038,
    0x100,0x104,0x108,0x110,0x114,0x118,0x120,0x124,0x128,
    0xa04,0xa10,0xa14,0xa18,0xa1c,0xa20,0xa40,0xa44,0xa48,0xa90,0xa94,0xa98,0xa9c
};
typedef struct { ULONG First,Count,Step,Phase; } DPU_SCALE_AXIS;
static BOOLEAN DpuScaleAxis(ULONG source,ULONG panel,ULONG begin,ULONG count,DPU_SCALE_AXIS *out) {
    if(!source || !panel || !count || begin+count>panel)return FALSE;
    ULONGLONG step64=((ULONGLONG)source<<21)/panel;
    if(!step64 || step64>((1ULL<<24)-1))return FALSE;
    ULONG step=(ULONG)step64;
    ULONGLONG phase64=(ULONGLONG)begin*step;
    ULONG first=(ULONG)(phase64>>21);
    ULONG phase=(ULONG)(phase64&((1u<<21)-1));
    if(first>=source)return FALSE;
    ULONG needed=(ULONG)(((ULONGLONG)phase+(ULONGLONG)(count-1)*step)>>21)+2u;
    ULONG avail=source-first;
    out->First=first;out->Count=(needed<avail)?needed:avail;out->Step=step;out->Phase=phase;
    return out->Count>0;
}
static VOID DpuScaleRestore(A830_DPU *d) {
    if(!d->ScaleReady)return;
    for(ULONG i=0;i<d->PipeCount;i++) {
        DPU_PIPE *p=d->Pipes+i;
        for(ULONG k=0;k<25;k++)Write(d,p->Base+kQseedRegs[k],p->ScaleSaved[k]);
    }
    d->ActiveSrcW=d->Adapter->DisplayInfo.Width;
    d->ActiveSrcH=d->Adapter->DisplayInfo.Height;
}
static BOOLEAN DpuScaleProgram(A830_DPU *d,ULONG srcW,ULONG srcH) {
    ULONG panW=d->Adapter->DisplayInfo.Width,panH=d->Adapter->DisplayInfo.Height;
    if(srcW==panW && srcH==panH){DpuScaleRestore(d);return TRUE;}
    if(!d->ScaleReady)return FALSE;
    DPU_SCALE_AXIS ax[4],ay[4];
    for(ULONG i=0;i<d->PipeCount;i++) {
        DPU_PIPE *p=d->Pipes+i;
        if(!DpuScaleAxis(srcW,panW,p->PanelX,p->PanelW,&ax[i]) ||
           !DpuScaleAxis(srcH,panH,p->PanelY,p->PanelH,&ay[i]))return FALSE;
    }
    for(ULONG i=0;i<d->PipeCount;i++) {
        DPU_PIPE *p=d->Pipes+i;
        ULONG b=p->Base;
        ULONG srcSize=(ay[i].Count<<16)|ax[i].Count;
        ULONG dstSize=(p->PanelH<<16)|p->PanelW;
        Write(d,b+0x000,srcSize);
        Write(d,b+0x008,(ay[i].First<<16)|ax[i].First);
        Write(d,b+0x038,p->ScaleSaved[2]|(1u<<31));
        Write(d,b+0x100,0);Write(d,b+0x104,0);Write(d,b+0x108,srcSize);
        Write(d,b+0x110,0);Write(d,b+0x114,0);Write(d,b+0x118,srcSize);
        Write(d,b+0x120,0);Write(d,b+0x124,0);Write(d,b+0x128,srcSize);
        Write(d,b+0xa10,ax[i].Step);Write(d,b+0xa14,ay[i].Step);
        Write(d,b+0xa18,ax[i].Step);Write(d,b+0xa1c,ay[i].Step);
        Write(d,b+0xa20,0x02040204u);
        Write(d,b+0xa40,srcSize);Write(d,b+0xa44,srcSize);Write(d,b+0xa48,dstSize);
        Write(d,b+0xa90,ax[i].Phase);Write(d,b+0xa94,ay[i].Phase);
        Write(d,b+0xa98,ax[i].Phase);Write(d,b+0xa9c,ay[i].Phase);
        Write(d,b+0xa04,0x80034001u); /* kOpModeBilinearOpaque */
    }
    d->ActiveSrcW=srcW;d->ActiveSrcH=srcH;
    return TRUE;
}

/* ===== DPU 12.0 4-LM 硬件光标平面 (DMA4=0x2c000 -> LM0+LM1, DMA5=0x2e000 -> LM2+LM3, Stage 6) ===== */
static ULONG DpuCursorProgram(A830_DPU *d,BOOLEAN forceHide) {
    if(!d->CursorReady || d->CtlCount<1)return 0;
    static const ULONG kPipeBase[2]={0x2c000u,0x2e000u};
    static const ULONG kActiveBit[2]={1u<<4,1u<<5};
    static const ULONG kPipeFlush[2]={1u<<13,1u<<14};
    static const ULONG kStageFlush[2]={(1u<<13)|(1u<<17)|(1u<<6)|(1u<<7),(1u<<14)|(1u<<17)|(1u<<8)|(1u<<9)};
    static const ULONG kFgSel[2]={0xc004u,0xc005u};
    static const ULONG kLmBase[2][2]={{0x44000u,0x45000u},{0x46000u,0x47000u}};

    DPU_CURSOR_HALF next[2];
    RtlZeroMemory(next,sizeof(next));
    ULONG panW=d->Adapter->DisplayInfo.Width,panH=d->Adapter->DisplayInfo.Height;
    ULONG halfW=panW/2u;
    ULONG bufIdx=d->CursorActiveIdx&1u;
    ULONGLONG bufPa=d->CursorBuf[bufIdx].Physical;
    ULONG pitch=d->CursorPitch;

    if(!forceHide && d->CursorVisible && d->CursorHasShape && d->CursorW && d->CursorH && bufPa && bufPa<=MAXULONG) {
        LONG px=d->CursorX-d->CursorHotX;
        LONG py=d->CursorY-d->CursorHotY;
        LONG l=px,t=py,r=px+(LONG)d->CursorW,b=py+(LONG)d->CursorH;
        if(l<0)l=0; if(t<0)t=0;
        if(r>(LONG)panW)r=(LONG)panW; if(b>(LONG)panH)b=(LONG)panH;
        if(l<r && t<b) {
            if(l<(LONG)halfW) {
                LONG lr=r<(LONG)halfW?r:(LONG)halfW;
                next[0].Active=TRUE;
                next[0].SrcX=(ULONG)(l-px);next[0].SrcY=(ULONG)(t-py);
                next[0].OutX=(ULONG)l;next[0].OutY=(ULONG)t;
                next[0].W=(ULONG)(lr-l);next[0].H=(ULONG)(b-t);
            }
            if(r>(LONG)halfW) {
                LONG rl=l>(LONG)halfW?l:(LONG)halfW;
                next[1].Active=TRUE;
                next[1].SrcX=(ULONG)(rl-px);next[1].SrcY=(ULONG)(t-py);
                next[1].OutX=(ULONG)(rl-(LONG)halfW);next[1].OutY=(ULONG)t;
                next[1].W=(ULONG)(r-rl);next[1].H=(ULONG)(b-t);
            }
        }
    }

    ULONG ctl=d->Ctls[0].Base;
    ULONG fetchAct=Read(d,ctl+0x0fc),pipeAct=Read(d,ctl+0x12c);
    BOOLEAN ctlChanged=FALSE;
    ULONG flushMask=0;

    for(ULONG h=0;h<2;h++) {
        BOOLEAN was=d->CursorHw[h].Active;
        BOOLEAN now=next[h].Active;
        ULONG pb=kPipeBase[h];
        if(now) {
            if(!was) {
                Write(d,pb+0x18,0);Write(d,pb+0x1c,0);Write(d,pb+0x20,0);
                Write(d,pb+0x28,0);Write(d,pb+0x170,0);
                Write(d,pb+0x44,d->CursorUbwcStatic);
                Write(d,pb+0x48,d->CursorFetchCfg);
                Write(d,pb+0x6c,d->CursorQosCtrl);
                Write(d,pb+0x30,0x000237ffu); /* Linear BGRA8888 + SRCC3_EN alpha */
                Write(d,pb+0x34,0x03020001u); /* B,G,R,A */
                Write(d,pb+0x38,1u<<31);      /* MDSS_MDP_OP_PE_OVERRIDE */
                Write(d,pb+0x100,0);Write(d,pb+0x104,0);
                Write(d,pb+0x110,0);Write(d,pb+0x114,0);
                Write(d,pb+0x120,0);Write(d,pb+0x124,0);
                for(ULONG m=0;m<2;m++) {
                    ULONG st6=kLmBase[h][m]+0x160u;
                    Write(d,st6+0x08,0x03ff0000u);
                    Write(d,st6+0x00,0x40000600u);
                    Write(d,st6+0x04,kFgSel[h]);
                }
                fetchAct|=kActiveBit[h];pipeAct|=kActiveBit[h];ctlChanged=TRUE;
            }
            ULONG srcSize=(next[h].H<<16)|next[h].W;
            Write(d,pb+0x14,(ULONG)bufPa);
            Write(d,pb+0x24,pitch);
            Write(d,pb+0x00,srcSize);
            Write(d,pb+0x108,srcSize);Write(d,pb+0x118,srcSize);Write(d,pb+0x128,srcSize);
            Write(d,pb+0x08,(next[h].SrcY<<16)|next[h].SrcX);
            Write(d,pb+0x0c,srcSize);
            Write(d,pb+0x10,(next[h].OutY<<16)|next[h].OutX);
            flushMask|=was?kPipeFlush[h]:kStageFlush[h];
        } else if(was) {
            for(ULONG m=0;m<2;m++) {
                ULONG st6=kLmBase[h][m]+0x160u;
                Write(d,st6+0x04,0xc0c0u);
                Write(d,st6+0x00,0);
                Write(d,st6+0x08,0);
            }
            fetchAct&=~kActiveBit[h];pipeAct&=~kActiveBit[h];ctlChanged=TRUE;
            flushMask|=kStageFlush[h];
        }
        d->CursorHw[h]=next[h];
    }
    if(ctlChanged) {
        Write(d,ctl+0x0fc,fetchAct);
        Write(d,ctl+0x12c,pipeAct);
    }
    return flushMask;
}

static VOID Flush(A830_DPU *d) {
    KeMemoryBarrier();
    for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask);

    if(!d->VideoMode && !d->AutoRefresh)for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x1c,1);
}
static BOOLEAN FlushComplete(A830_DPU *d) {
    ULONG extra=d->TransactionFlushMask;
    for(ULONG i=0;i<d->CtlCount;i++) {
        ULONG mask=d->Ctls[i].Mask|(i==0?extra:0);
        if(Read(d,d->Ctls[i].Base+0x18)&mask)return FALSE;
    }
    return TRUE;
}
static VOID RestoreTransaction(A830_DPU *d) {
    if(!d->TransactionGated)return;

    Write(d,d->Intf+0x2b4,d->TransactionAuto);
    Write(d,d->Intf+0x288,d->TransactionSync);KeMemoryBarrier();
    d->TransactionGated=FALSE;
}
static VOID CompleteTransaction(A830_DPU *d) {
    if(d->TransactionHasFlip) {
        InterlockedIncrement64(&d->OwnershipSequence);
        InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutAddress,(LONG64)d->TransactionAddress);
        InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutPresentId,(LONG64)d->TransactionPresentId);
        InterlockedExchange64(&d->ActivePhysical,ReadAcquire64(&d->TransactionPhysical));
        InterlockedExchange64(&d->Applied,d->TransactionSequence);

        InterlockedExchange64(&d->TransactionPhysical,0);
        InterlockedIncrement64(&d->OwnershipSequence);
        InterlockedExchange(&d->WakeNeeded,1);
    }
    d->TransactionHasFlip=FALSE;
    d->TransactionFlushMask=0;
    d->TransactionState=0;
}
static VOID FailTransaction(A830_DPU *d,NTSTATUS status) {
    RestoreTransaction(d);d->TransactionState=4;
    A830SetFailure(d->Adapter,status);InterlockedExchange(&d->WakeNeeded,1);
}

static BOOLEAN AdvanceTransaction(PVOID context) {
    A830_DPU *d=context;
    if(d->Stopping || d->Changing || ReadAcquire(&d->PanelSleeping) || !d->Enabled || d->TransactionState==4)return TRUE;
    if(d->VideoMode) {
        if(!d->TransactionState) {
            LONG64 sequence=ReadAcquire64(&d->Queued);
            BOOLEAN hasFlip=!((sequence&1)) && sequence>ReadAcquire64(&d->Applied);
            BOOLEAN hasCursor=d->CursorReady && InterlockedCompareExchange(&d->CursorDirty,0,0)!=0;
            if(!hasFlip && !hasCursor)return TRUE;
            if(!(Read(d,d->Intf+0x000)&1u))return TRUE;
            if(!FlushComplete(d))return TRUE;

            ULONG flushMask=0;
            if(hasFlip) {
                InterlockedIncrement64(&d->OwnershipSequence);
                d->TransactionSequence=sequence;d->TransactionAddress=d->PendingAddress;
                d->TransactionPresentId=d->PendingPresentId;
                d->TransactionPitch=d->PendingPitch;
                d->TransactionFormat=d->PendingFormat;d->TransactionHdr=d->PendingHdr;
                d->TransactionSrcW=d->PendingSrcW?d->PendingSrcW:d->Adapter->DisplayInfo.Width;
                d->TransactionSrcH=d->PendingSrcH?d->PendingSrcH:d->Adapter->DisplayInfo.Height;
                InterlockedExchange64(&d->TransactionPhysical,ReadAcquire64(&d->PendingPhysical));
                InterlockedIncrement64(&d->OwnershipSequence);

                if(d->ScaleReady && (d->TransactionSrcW!=d->ActiveSrcW || d->TransactionSrcH!=d->ActiveSrcH)) {
                    DpuScaleProgram(d,d->TransactionSrcW,d->TransactionSrcH);
                }
                BOOLEAN scaled=(d->ActiveSrcW!=d->Adapter->DisplayInfo.Width || d->ActiveSrcH!=d->Adapter->DisplayInfo.Height);
                ULONGLONG physical=(ULONGLONG)ReadAcquire64(&d->TransactionPhysical);
                for(ULONG i=0;i<d->PipeCount;i++) {
                    DPU_PIPE *p=d->Pipes+i;
                    if(scaled) {
                        Write(d,p->Base+0x14,(ULONG)physical);
                    } else {
                        if(p->OffsetPitch!=d->Adapter->DisplayInfo.Pitch){p->OffsetPitch=d->Adapter->DisplayInfo.Pitch;p->Row=p->Offset/p->OffsetPitch;p->Column=p->Offset%p->OffsetPitch;}
                        Write(d,p->Base+0x14,(ULONG)physical+p->Row*d->TransactionPitch+p->Column);
                    }
                    Write(d,p->Base+0x24,(p->OriginalStride&0xffff0000u)|d->TransactionPitch);
                    if(p->Format!=d->TransactionFormat) {
                        ULONG format=d->TransactionFormat,source=0x236ffu,unpack=0x03020001u;
                        if(format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10)source|=0x4000u;
                        if(format==D3DDDIFMT_A8B8G8R8 || format==D3DDDIFMT_A2B10G10R10)unpack=0x03010002u;
                        if(format==(ULONG)d->Adapter->DisplayInfo.ColorFormat){source=p->OriginalFormat;unpack=p->OriginalUnpack;}
                        Write(d,p->Base+0x30,source);Write(d,p->Base+0x34,unpack);p->Format=format;
                    }
                    if(p->Hdr!=d->TransactionHdr) {
                        static const ULONG matrix[]={0xb4843d60u,0x0000abdcu,0x3c4dac2eu,0x0000a15fu,0xa50419c8u,
                            0x00003c11u,0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
                        for(ULONG j=0;j<RTL_NUMBER_OF(matrix);j++)Write(d,p->Base+0x704+j*4,
                            d->TransactionHdr?matrix[j]:p->OriginalColor[j+1]);
                        Write(d,p->Base+0x700,d->TransactionHdr?0x300456u:p->OriginalColor[0]);p->Hdr=d->TransactionHdr;
                    }
                }
                flushMask|=d->Ctls[0].Mask;
                d->TransactionHasFlip=TRUE;
                InterlockedIncrement64(&d->StatFlips);
            }
            if(hasCursor) {
                InterlockedExchange(&d->CursorDirty,0);
                flushMask|=DpuCursorProgram(d,FALSE);
            }
            if(!flushMask)return TRUE;
            d->TransactionFlushMask=flushMask;
            KeMemoryBarrier();
            d->TransactionFrame=TxFrame(d);
            for(ULONG i=0;i<d->CtlCount;i++) {
                ULONG m=(i==0)?flushMask:(hasFlip?d->Ctls[i].Mask:0);
                if(m)Write(d,d->Ctls[i].Base+0x18,m);
            }
            KeMemoryBarrier();
            d->TransactionState=2;d->TransactionWait=2000;
            return TRUE;
        }
        if(FlushComplete(d) && TxFrame(d)!=d->TransactionFrame) {
            BOOLEAN wasFlip=d->TransactionHasFlip;
            CompleteTransaction(d);
            if(wasFlip)InterlockedIncrement64(&d->StatFlipsDone);
        } else {
            d->TransactionWait=PollStep(d);
        }
        return TRUE;
    }
    if(!d->TransactionState) {
        LONG64 sequence=ReadAcquire64(&d->Queued);
        if((sequence&1) || sequence<=ReadAcquire64(&d->Applied))return TRUE;
        d->TransactionSync=Read(d,d->Intf+0x288);d->TransactionAuto=Read(d,d->Intf+0x2b4);
        if(!A830DpuTimingValid(d->TransactionSync,d->TransactionAuto)) {
            RecoverTiming(d);return TRUE;
        }
        d->SavedSync=d->TransactionSync;d->SavedAuto=d->TransactionAuto;
        InterlockedIncrement64(&d->OwnershipSequence);
        d->TransactionSequence=sequence;d->TransactionAddress=d->PendingAddress;
        d->TransactionPresentId=d->PendingPresentId;
        d->TransactionPitch=d->PendingPitch;
        d->TransactionFormat=d->PendingFormat;d->TransactionHdr=d->PendingHdr;
        InterlockedExchange64(&d->TransactionPhysical,ReadAcquire64(&d->PendingPhysical));
        InterlockedIncrement64(&d->OwnershipSequence);
        d->TransactionGated=TRUE;

        Write(d,d->Intf+0x288,d->TransactionSync&~(1u<<20));
        Write(d,d->Intf+0x2b4,d->TransactionAuto&~(1u<<31));KeMemoryBarrier();
        if((Read(d,d->Intf+0x288)&(1u<<20)) || (Read(d,d->Intf+0x2b4)&(1u<<31))) {
            FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
        }
        d->TransactionState=1;d->LineTime=0;

    }
    if(d->TransactionState==2) {
        ULONG sync=Read(d,d->Intf+0x288),autorefresh=Read(d,d->Intf+0x2b4);
        if(!A830DpuTimingValid(sync,autorefresh)) {
            RecoverTiming(d);return TRUE;
        }
    }
    ULONG line=Read(d,d->Intf+0x2b0)&0xffffu;
    BOOLEAN active=line>0 && line<d->Adapter->DisplayInfo.Height;
    ULONGLONG now=PreciseTime(),step=PollStep(d);d->TransactionWait=2000;
    if(active && d->LineTime && line>d->Line && now-d->LineTime<=d->Period) {
        ULONGLONG remaining=(d->Adapter->DisplayInfo.Height-line)*(now-d->LineTime)/(line-d->Line);
        d->TransactionWait=remaining>step*4?min(remaining/2,d->Period/8):step;
    }
    d->Line=line;d->LineTime=active?now:0;
    if(d->TransactionState==1) {
        if(active)return TRUE;

        Write(d,d->Intf+0x808,1);Write(d,0x18,d->PpMask);KeMemoryBarrier();
        if((Read(d,d->Intf+0x804)&1) || (Read(d,0x14)&d->PpMask)) {
            FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
        }
        ULONGLONG physical=(ULONGLONG)ReadAcquire64(&d->TransactionPhysical);

        for(ULONG i=0;i<d->PipeCount;i++) {
            DPU_PIPE *p=d->Pipes+i;
            if(p->OffsetPitch!=d->Adapter->DisplayInfo.Pitch){p->OffsetPitch=d->Adapter->DisplayInfo.Pitch;p->Row=p->Offset/p->OffsetPitch;p->Column=p->Offset%p->OffsetPitch;}
            Write(d,p->Base+0x14,(ULONG)physical+p->Row*d->TransactionPitch+p->Column);
            Write(d,p->Base+0x24,(p->OriginalStride&0xffff0000u)|d->TransactionPitch);
            if(p->Format!=d->TransactionFormat) {
                ULONG format=d->TransactionFormat,source=0x236ffu,unpack=0x03020001u;
                if(format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10)source|=0x4000u;
                if(format==D3DDDIFMT_A8B8G8R8 || format==D3DDDIFMT_A2B10G10R10)unpack=0x03010002u;
                if(format==(ULONG)d->Adapter->DisplayInfo.ColorFormat){source=p->OriginalFormat;unpack=p->OriginalUnpack;}
                Write(d,p->Base+0x30,source);Write(d,p->Base+0x34,unpack);p->Format=format;
            }
            if(p->Hdr!=d->TransactionHdr) {
                static const ULONG matrix[]={0xb4843d60u,0x0000abdcu,0x3c4dac2eu,0x0000a15fu,0xa50419c8u,
                    0x00003c11u,0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
                for(ULONG j=0;j<RTL_NUMBER_OF(matrix);j++)Write(d,p->Base+0x704+j*4,
                    d->TransactionHdr?matrix[j]:p->OriginalColor[j+1]);
                Write(d,p->Base+0x700,d->TransactionHdr?0x300456u:p->OriginalColor[0]);p->Hdr=d->TransactionHdr;
            }
        }

        KeMemoryBarrier();
        for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask);
        d->TransactionFrame=TxFrame(d);RestoreTransaction(d);d->TransactionState=2;d->LineTime=0;

        return TRUE;
    }
    if(active)return TRUE;
    ULONG event=Read(d,d->Intf+0x804);if(!(event&1u))return TRUE;
    ULONG done=Read(d,0x14)&d->PpMask;if(!done)return TRUE;
    if(d->TransactionState==2 && A830DpuCommitComplete(d->TransactionFrame,
        TxFrame(d),active,event,done,FlushComplete(d))) {
        CompleteTransaction(d);
    }
    return TRUE;
}
static VOID Poll(PEX_TIMER timer,PVOID context) {
    A830_DPU *d=context;UNREFERENCED_PARAMETER(timer);
    KIRQL old;KeAcquireSpinLock(&d->Adapter->QueueLock,&old);
    ULONGLONG due=d->PollDue;d->PollDue=0;
    KeReleaseSpinLock(&d->Adapter->QueueLock,old);
    if(d->Stopping || d->Changing || ReadAcquire(&d->PanelSleeping) || !d->Enabled || d->TransactionState==4)return;
    ULONGLONG now=PreciseTime(),late=due && now>due?now-due:0;
    d->TimerLate=max(min(late,d->Period/4),d->TimerLate-d->TimerLate/32);
    if(d->VideoMode) {
        ULONG frame=TxFrame(d);
        ULONG delta=frame-d->LastFrame;
        BOOLEAN edge=delta!=0;
        if(edge)d->LastFrame=frame;
        if(d->TransactionState || ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied)) {
            BOOLEAN advanced=FALSE;
            NTSTATUS transaction=d->Adapter->Dxgk.DxgkCbSynchronizeExecution(d->Adapter->Dxgk.DeviceHandle,AdvanceTransaction,d,0,&advanced);
            if(!NT_SUCCESS(transaction))A830SetFailure(d->Adapter,transaction);
        }
        if(InterlockedExchange(&d->WakeNeeded,0)){
            KeSetEvent(&d->Adapter->Wake,IO_NO_INCREMENT,FALSE);
            QcomGpuScanoutNotifyStage(d->Adapter);
        }
        if(d->TransactionState==4)return;
        now=PreciseTime();ULONGLONG gap=d->LastSample?now-d->LastSample:0;d->LastSample=now;
        if(edge) {
            InterlockedIncrement64(&d->Adapter->StatTickCount);
            if(delta>1 || gap>d->Period*3/2) {
                d->LastEdge=now;d->EdgeError=min(gap/2,d->Period/4);
            } else if(gap && gap<=d->Period/4) {
                SampleEdge(d,now-gap/2);d->EdgeError=gap/2;
            } else {
                d->LastEdge=now;d->EdgeError=min(max(d->EdgeError,8000ULL),d->Period/4);
            }
            d->PollBegin=now;
        }
        if(edge && d->Vsync) {
            BOOLEAN result=FALSE;
            NTSTATUS status=d->Adapter->Dxgk.DxgkCbSynchronizeExecution(
                d->Adapter->Dxgk.DeviceHandle,A830NotifyVsync,d->Adapter,0,&result);
            if(!NT_SUCCESS(status))A830SetFailure(d->Adapter,status);
            else InterlockedIncrement64(&d->Adapter->StatNotifyCount);
        }
        now=PreciseTime();ULONGLONG step=PollStep(d),guard=max(step*2,6000ULL),wait=d->LastEdge?step:2000;
        if(d->LastEdge) {
            ULONGLONG elapsed=edge?now-d->LastEdge:d->PollBegin-d->LastEdge+d->Period/2;
            ULONGLONG next=d->LastEdge+(elapsed/d->Period+1)*d->Period;
            ULONGLONG lead=min(d->EdgeError+guard+d->TimerLate,d->Period/3);
            if(next>now)wait=next-now>lead?next-now-lead:step;
        }
        if(!d->Vsync && d->Applied==InterlockedCompareExchange64(&d->Queued,0,0))wait=100000;
        else if(now-d->PollBegin>d->Period*2)wait=min(wait,2000ULL);
        else if(d->LastEdge && now-d->LastEdge>d->Period*32)wait=min(wait,2000ULL);
        if(d->TransactionState)wait=min(wait,2000ULL);
        else if(ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied))wait=min(wait,2000ULL);
        if(!d->Vsync && !d->TransactionState && ReadAcquire64(&d->Queued)<=ReadAcquire64(&d->Applied))return;
        KeAcquireSpinLock(&d->Adapter->QueueLock,&old);SetPoll(d,now+wait);
        KeReleaseSpinLock(&d->Adapter->QueueLock,old);
        return;
    }
    if(d->TransactionState || ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied)) {
        BOOLEAN advanced=FALSE;
        NTSTATUS transaction=d->Adapter->Dxgk.DxgkCbSynchronizeExecution(d->Adapter->Dxgk.DeviceHandle,AdvanceTransaction,d,0,&advanced);
        if(!NT_SUCCESS(transaction))A830SetFailure(d->Adapter,transaction);
    }
    if(InterlockedExchange(&d->WakeNeeded,0)){
        KeSetEvent(&d->Adapter->Wake,IO_NO_INCREMENT,FALSE);
        QcomGpuScanoutNotifyStage(d->Adapter);
    }
    if(d->TransactionState==4)return;
    now=PreciseTime();ULONGLONG gap=d->LastSample?now-d->LastSample:0;d->LastSample=now;
    BOOLEAN edge=(Read(d,d->Intf+0x804)&8)!=0;
    if(edge) {
        Write(d,d->Intf+0x808,8);
        if(gap>d->Period*3/2)d->LastEdge=0;
        else if(gap && gap<=d->Period/4) {
            SampleEdge(d,now-gap/2);d->EdgeError=gap/2;
        }
        else if(!d->LastEdge)d->LastEdge=now;
        d->PollBegin=now;
    }
    if(edge && d->Vsync) {
        BOOLEAN result=FALSE;
        NTSTATUS status=d->Adapter->Dxgk.DxgkCbSynchronizeExecution(
            d->Adapter->Dxgk.DeviceHandle,A830NotifyVsync,d->Adapter,0,&result);
        if(!NT_SUCCESS(status))A830SetFailure(d->Adapter,status);
    }

    now=PreciseTime();ULONGLONG step=PollStep(d),guard=step*2,wait=d->LastEdge?step:2000;
    if(d->LastEdge) {
        ULONGLONG elapsed=edge?now-d->LastEdge:d->PollBegin-d->LastEdge+d->Period/2;
        ULONGLONG next=d->LastEdge+(elapsed/d->Period+1)*d->Period;
        ULONGLONG lead=d->EdgeError+(d->TimerLate<guard?guard-d->TimerLate:0);
        if(next>now)wait=next-now>lead?next-now-lead:step;
    }
    if((!d->Vsync && d->Applied==InterlockedCompareExchange64(&d->Queued,0,0)) ||
       now-d->PollBegin>d->Period*2)wait=100000;
    else if(d->LastEdge && now-d->LastEdge>d->Period*32)wait=min(wait,2000);
    if(d->TransactionState)wait=min(wait,d->TransactionWait);
    else if(ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied))wait=min(wait,2000);
    if(!d->Vsync && !d->TransactionState && ReadAcquire64(&d->Queued)<=ReadAcquire64(&d->Applied))return;
    KeAcquireSpinLock(&d->Adapter->QueueLock,&old);SetPoll(d,now+wait);
    KeReleaseSpinLock(&d->Adapter->QueueLock,old);
}
static NTSTATUS Translation(A830_DPU *d) {
    if(!TranslationProved(d->Adapter))return STATUS_NOT_SUPPORTED;

    for(ULONG i=0;i<2;i++) {
        ULONG slot=Platform.Slots[i];if(slot>=128)return STATUS_NOT_SUPPORTED;
        ULONG smr=READ_REGISTER_ULONG((PULONG)(d->Smmu+0x800+slot*4));
        ULONG value=READ_REGISTER_ULONG((PULONG)(d->Smmu+0xc00+slot*4));
        if(smr!=Platform.Smr[i] || value!=Platform.S2cr[i])return STATUS_DEVICE_CONFIGURATION_ERROR;
        if(((value>>16)&3u)==0) {
            ULONG bank=value&255u,shift=(Platform.SmmuId1&0x80000000u)?16u:12u;
            ULONG pages=1u<<(((Platform.SmmuId1>>28)&7u)+1),sctlr=0,cbar=0;
            NTSTATUS status=ReadPlatform(0x15000000ULL+((ULONGLONG)(pages+bank)<<shift),&sctlr);
            if(NT_SUCCESS(status))status=ReadPlatform(0x15000000ULL+(1ULL<<shift)+bank*4,&cbar);
            if(!NT_SUCCESS(status))return status;
            if(sctlr!=Platform.Sctlr[i] || cbar!=Platform.Cbar[i])return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Start(A830_ADAPTER *a) {
    NTSTATUS status=STATUS_SUCCESS;A830_DPU *d=NULL;
    if(a->Dpu)DPU_START_FAIL(1,STATUS_NOT_SUPPORTED);
    if(!TranslationProved(a))DPU_START_FAIL(2,STATUS_DEVICE_NOT_READY);
    if(!QcomGpuScanoutStagingReady(a))DPU_START_FAIL(3,STATUS_NOT_SUPPORTED);
    d=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*d),GPU_TAG);
    if(!d)DPU_START_FAIL(4,STATUS_INSUFFICIENT_RESOURCES);
    d->Adapter=a;d->Period=10000000ULL/A830RefreshRate(a);d->EdgeError=10000;a->Dpu=d;
    status=Clocks(d);if(!NT_SUCCESS(status))DPU_START_FAIL(5,status);
    if((READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x816c))&0x71fu)<=1)d->VsyncHz=19200000;

    if(!TranslationProved(a))DPU_START_FAIL(6,STATUS_NOT_SUPPORTED);
    PHYSICAL_ADDRESS p;p.QuadPart=0xae01000;
    d->Registers=MmMapIoSpaceEx(p,DPU_REGISTER_BYTES,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x15000000;d->Smmu=MmMapIoSpaceEx(p,0x1000,PAGE_READONLY|PAGE_NOCACHE);
    if(!d->Registers || !d->Smmu)DPU_START_FAIL(7,STATUS_INSUFFICIENT_RESOURCES);
    status=Translation(d);if(!NT_SUCCESS(status))DPU_START_FAIL(8,status);
    ULONGLONG firmware=(ULONGLONG)a->DisplayInfo.PhysicAddress.QuadPart;
    if(firmware>MAXULONG)DPU_START_FAIL(9,STATUS_NOT_SUPPORTED);
    ULONG active=0,flush=0;
    for(ULONG i=0;i<RTL_NUMBER_OF(PipeDescriptions);i++) {
        ULONG base=PipeDescriptions[i].Base,address=Read(d,base+0x14),stride=Read(d,base+0x24);
        if((ULONGLONG)address<firmware || (ULONGLONG)address>=firmware+a->FramebufferSize ||
           (stride&0xffffu)!=a->DisplayInfo.Pitch)continue;
        if((Read(d,base+0x30)&0xc0000000u) || Read(d,base+0x170))DPU_START_FAIL(18,STATUS_NOT_SUPPORTED);
        DPU_PIPE *pipe=d->Pipes+d->PipeCount++;
        pipe->Base=base;pipe->OriginalAddress=address;pipe->OriginalStride=stride;
        pipe->OriginalFormat=Read(d,base+0x30);pipe->OriginalUnpack=Read(d,base+0x34);
        pipe->Format=a->DisplayInfo.ColorFormat;
        for(ULONG j=0;j<RTL_NUMBER_OF(pipe->OriginalColor);j++)pipe->OriginalColor[j]=Read(d,base+0x700+j*4);
        pipe->Offset=(ULONG)((ULONGLONG)address-firmware);
        pipe->OffsetPitch=a->DisplayInfo.Pitch;pipe->Row=pipe->Offset/pipe->OffsetPitch;pipe->Column=pipe->Offset%pipe->OffsetPitch;
        active|=PipeDescriptions[i].Active;flush|=PipeDescriptions[i].Flush;
    }
    g_DpuDiag.PipeCount=d->PipeCount;g_DpuDiag.PipeActive=active;g_DpuDiag.PipeFlush=flush;
    if(d->PipeCount>0) {
        DPU_PIPE *p=d->Pipes;
        g_DpuDiag.Pipe0Base=p->Base;g_DpuDiag.Pipe0Addr=(ULONGLONG)p->OriginalAddress;
        g_DpuDiag.Pipe0Stride=p->OriginalStride;g_DpuDiag.Pipe0Offset=p->Offset;
        g_DpuDiag.Pipe0Row=p->Row;g_DpuDiag.Pipe0Column=p->Column;
        g_DpuDiag.Pipe0Format=p->OriginalFormat;g_DpuDiag.Pipe0Unpack=p->OriginalUnpack;
    }
    if(d->PipeCount>1) {
        DPU_PIPE *p=d->Pipes+1;
        g_DpuDiag.Pipe1Base=p->Base;g_DpuDiag.Pipe1Addr=(ULONGLONG)p->OriginalAddress;
        g_DpuDiag.Pipe1Stride=p->OriginalStride;g_DpuDiag.Pipe1Offset=p->Offset;
        g_DpuDiag.Pipe1Row=p->Row;g_DpuDiag.Pipe1Column=p->Column;
        g_DpuDiag.Pipe1Format=p->OriginalFormat;g_DpuDiag.Pipe1Unpack=p->OriginalUnpack;
    }
    if(!d->PipeCount)DPU_START_FAIL(10,STATUS_NOT_SUPPORTED);
    ULONG intfs=0;
    for(ULONG i=0;i<6;i++) {
        ULONG base=0x15000+i*0x1000,pipes=Read(d,base+0x12c);
        ULONG ci=d->CtlCount;
        if(ci<8) {
            g_DpuDiag.CtlPipes[ci]=pipes;
            g_DpuDiag.CtlIntfs[ci]=Read(d,base+0xf4);
            g_DpuDiag.CtlMixers[ci]=Read(d,base+0x130);
        }
        if(!(pipes&active))continue;
        if(pipes&~active)DPU_START_FAIL(19,STATUS_NOT_SUPPORTED);
        if(d->CtlCount<6) {
            d->Ctls[d->CtlCount].Base=base;d->Ctls[d->CtlCount++].Mask=flush;
        }
        intfs|=Read(d,base+0xf4);
    }
    g_DpuDiag.CtlCount=d->CtlCount;g_DpuDiag.Intfs=intfs;
    if(!d->CtlCount || !intfs)DPU_START_FAIL(11,STATUS_NOT_SUPPORTED);
    ULONG mixers=0;for(ULONG i=0;i<d->CtlCount;i++)mixers|=Read(d,d->Ctls[i].Base+0x130);
    g_DpuDiag.Mixers=mixers;g_DpuDiag.PpStatus=Read(d,0x14)&d->PpMask;
    g_DpuDiag.PpMask=d->PpMask;

    /* 拓扑校验：只接受实测过的 0x1 / 0x3 / 0xF（LM0;LM0-1;LM0-3），拒绝未知位。
       erhai 实测 mixers=0xF（3392 宽需 4 个 LM 分屏），原先仅允许 0x1/0x3 会必然失败。 */
    if(!(mixers&1u) || (mixers&~0xFu) ||
       (mixers!=0x1u && mixers!=0x3u && mixers!=0xFu))DPU_START_FAIL(12,STATUS_NOT_SUPPORTED);
    d->PpMask=(mixers&0xFu)<<8;
    g_DpuDiag.PpMask=d->PpMask;
    g_DpuDiag.PpStatus=Read(d,0x14)&d->PpMask;
    {
        /* 确定主 INTF（erhai 为 Dual-DSI intfs=0x6 -> INTF1=0x35000） */
        ULONG intf0=0;
        for(ULONG i=0;i<4;i++)if(intfs&(1u<<i)){intf0=0x34000+i*0x1000;break;}
        if(!intf0)DPU_START_FAIL(11,STATUS_NOT_SUPPORTED);
        d->Intf=intf0;g_DpuDiag.Intf=intf0;
        /* 读取 Video-Mode 核心状态寄存器并落盘 */
        ULONG offsets[16];ULONG tags[16];ULONG total=0;
        offsets[total]=intf0+0x000;tags[total++]=1; /* INTF_TIMING_ENGINE_EN */
        offsets[total]=intf0+0x004;tags[total++]=2; /* INTF_CONFIG */
        offsets[total]=intf0+0x0a8;tags[total++]=3; /* INTF_FRAME_LINE_COUNT_EN */
        offsets[total]=intf0+0x0ac;tags[total++]=4; /* INTF_FRAME_COUNT */
        offsets[total]=intf0+0x0b0;tags[total++]=5; /* INTF_LINE_COUNT */
        offsets[total]=intf0+0x804;tags[total++]=6; /* INTF_INTR_STATUS */
        offsets[total]=d->Ctls[0].Base+0x18;tags[total++]=7; /* CTL_FLUSH */
        offsets[total]=intf0+0x284;tags[total++]=8; /* INTF_TEAR_CHECK_EN */
        DpuProbeRun(d,offsets,tags,total);
        if((g_DpuDiag.Probe[0]&1u) && !(g_DpuDiag.Probe[7]&1u)) {
            /* Dual-DSI Video-Mode（erhai XN242 3392x2400@120Hz）：
               先验证 INTF_FRAME_COUNT 自增并实测帧周期，再在不改地址的前提下做一次
               CTL_FLUSH 自检，确认硬件在下一 VSYNC 原子锁存并清零 CTL_FLUSH 才启用。 */
            d->VideoMode=TRUE;d->VsyncHz=0;
            LARGE_INTEGER pause;pause.QuadPart=-5000; /* 0.5ms */
            ULONG f0=TxFrame(d),f1=f0,f2=f0;
            ULONGLONG t1=0,t2=0,deadline=PreciseTime()+1000000;
            while(f1==f0 && PreciseTime()<deadline){KeDelayExecutionThread(KernelMode,FALSE,&pause);f1=TxFrame(d);}
            t1=PreciseTime();
            if(f1==f0)DPU_START_FAIL(21,STATUS_IO_TIMEOUT);
            f2=f1;
            while(f2==f1 && PreciseTime()<deadline){KeDelayExecutionThread(KernelMode,FALSE,&pause);f2=TxFrame(d);}
            t2=PreciseTime();
            if(f2==f1)DPU_START_FAIL(21,STATUS_IO_TIMEOUT);
            ULONGLONG measured=(f2>f1)?(t2-t1)/(f2-f1):(t2-t1);
            if(measured>=40000 && measured<=200000)d->Period=measured;
            g_DpuDiag.Probe[8]=f1;g_DpuDiag.Probe[9]=f2;g_DpuDiag.Probe[10]=(ULONG)measured;
            /* 不改任何 pipe 地址，执行一次无害 CTL_FLUSH 自检 */
            ULONG beforeFlush=TxFrame(d);
            KeMemoryBarrier();
            for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask);
            KeMemoryBarrier();
            g_DpuDiag.Probe[11]=Read(d,d->Ctls[0].Base+0x18);
            deadline=PreciseTime()+800000;
            while(PreciseTime()<deadline && (!FlushComplete(d) || TxFrame(d)==beforeFlush))
                KeDelayExecutionThread(KernelMode,FALSE,&pause);
            g_DpuDiag.Probe[12]=Read(d,d->Ctls[0].Base+0x18);
            g_DpuDiag.Probe[13]=TxFrame(d);
            g_DpuDiag.ProbeDone=14;
            if(!FlushComplete(d) || TxFrame(d)==beforeFlush)DPU_START_FAIL(22,STATUS_IO_TIMEOUT);
            d->LastFrame=TxFrame(d);d->LastEdge=PreciseTime();
            if(intfs==0x6u && Read(d,0x35008)==0x02c80020u && Read(d,0x3500c)==0x001ce090u &&
               Read(d,0x36008)==0x02c80020u && Read(d,0x3600c)==0x001ce090u) {
                PHYSICAL_ADDRESS dp0,dp1;
                dp0.QuadPart=0xae94000;dp1.QuadPart=0xae96000;
                d->Dsi[0]=MmMapIoSpaceEx(dp0,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
                d->Dsi[1]=MmMapIoSpaceEx(dp1,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
                if(d->Dsi[0] && d->Dsi[1] &&
                   READ_REGISTER_ULONG((PULONG)(d->Dsi[0]+0x000))==0x20090000u &&
                   READ_REGISTER_ULONG((PULONG)(d->Dsi[1]+0x000))==0x20090000u) {
                    d->VideoDfps=TRUE;
                } else {
                    if(d->Dsi[0]){MmUnmapIoSpace(d->Dsi[0],PAGE_SIZE);d->Dsi[0]=NULL;}
                    if(d->Dsi[1]){MmUnmapIoSpace(d->Dsi[1],PAGE_SIZE);d->Dsi[1]=NULL;}
                }
            }
            /* 1) 探测 QSEED4 四路分屏无黑边硬件缩放能力 (4x VIG0..3, rev=0x3004, offset=0) */
            d->ActiveSrcW=a->DisplayInfo.Width;d->ActiveSrcH=a->DisplayInfo.Height;
            if(d->PipeCount==4 && mixers==0xFu) {
                BOOLEAN scaleOk=TRUE;
                for(ULONG i=0;i<4;i++) {
                    DPU_PIPE *p=d->Pipes+i;
                    if(p->Base>0x0a000u || p->Offset!=0 || Read(d,p->Base+0xa00)!=0x3004u){scaleOk=FALSE;break;}
                    for(ULONG k=0;k<25;k++)p->ScaleSaved[k]=Read(d,p->Base+kQseedRegs[k]);
                    ULONG srcXy=p->ScaleSaved[1];
                    ULONG outSize=Read(d,p->Base+0x00c);
                    p->PanelX=srcXy&0xffffu;p->PanelY=srcXy>>16;
                    p->PanelW=outSize&0xffffu;p->PanelH=outSize>>16;
                    if(!p->PanelW || !p->PanelH || p->PanelX+p->PanelW>a->DisplayInfo.Width || p->PanelY+p->PanelH>a->DisplayInfo.Height){
                        scaleOk=FALSE;break;
                    }
                }
                d->ScaleReady=scaleOk;
            }
            /* 2) 探测 DPU 12.0 DMA4/DMA5 Stage 6 硬件光标能力并分配双缓冲 <4GiB 连续物理面 */
            if(d->CtlCount==1 && mixers==0xFu) {
                ULONG ctl0=d->Ctls[0].Base;
                BOOLEAN freePipes=((Read(d,ctl0+0x0fc)|Read(d,ctl0+0x12c))&((1u<<4)|(1u<<5)))==0;
                BOOLEAN freeStage6=(Read(d,0x44164u)==0xc0c0u && Read(d,0x45164u)==0xc0c0u &&
                                    Read(d,0x46164u)==0xc0c0u && Read(d,0x47164u)==0xc0c0u);
                if(freePipes && freeStage6) {
                    ULONG u=Read(d,0x04044u),f=Read(d,0x04048u),q=Read(d,0x0406cu);
                    d->CursorUbwcStatic=u?u:0xc0000101u;
                    d->CursorFetchCfg=f?f:0x00000087u;
                    d->CursorQosCtrl=q?q:0x00000001u;
                    if(NT_SUCCESS(GpuAllocateContiguous(&d->CursorBuf[0],256u*256u*4u,MmWriteCombined,MAXULONG,0)) &&
                       NT_SUCCESS(GpuAllocateContiguous(&d->CursorBuf[1],256u*256u*4u,MmWriteCombined,MAXULONG,0))) {
                        d->CursorReady=TRUE;
                    } else {
                        GpuFree(&d->CursorBuf[0]);GpuFree(&d->CursorBuf[1]);
                    }
                }
            }
            goto enable_timer;
        }
    }
    g_DpuDiag.Intf=d->Intf;
    g_DpuDiag.IntfAuto=Read(d,d->Intf+0x2b4);
    g_DpuDiag.IntfTe=Read(d,d->Intf+0x284);
    g_DpuDiag.IntfSync=Read(d,d->Intf+0x288);
    g_DpuDiag.IntfIntr=Read(d,d->Intf+0x804);
    if(g_DpuDiag.IntfAuto!=0x80000001u || !(g_DpuDiag.IntfTe&1) ||
       (g_DpuDiag.IntfSync&0x180000u)!=0x180000u) {
        DPU_START_FAIL(13,STATUS_DEVICE_NOT_READY);
    }
    d->SavedSync=Read(d,d->Intf+0x288);d->SavedAuto=Read(d,d->Intf+0x2b4);

    Write(d,0x10,Read(d,0x10)&~d->PpMask);Write(d,d->Intf+0x800,Read(d,d->Intf+0x800)&~9u);
    ULONG initial=TxFrame(d),frame=initial;
    ULONGLONG deadline=PreciseTime()+500000;
    LARGE_INTEGER pause;pause.QuadPart=-10000;
    do {
        KeDelayExecutionThread(KernelMode,FALSE,&pause);frame=TxFrame(d);
    } while(frame==initial && PreciseTime()<deadline);
    if(frame==initial)DPU_START_FAIL(14,STATUS_IO_TIMEOUT);
    {

        Write(d,d->Intf+0x808,8);ULONG edges=0;
        deadline=PreciseTime()+500000;
        do {
            KeDelayExecutionThread(KernelMode,FALSE,&pause);
            if(Read(d,d->Intf+0x804)&8) {
                Write(d,d->Intf+0x808,8);d->LastEdge=PreciseTime();edges++;
            }
        }while(edges<2 && PreciseTime()<deadline);
        if(edges<2)DPU_START_FAIL(15,STATUS_IO_TIMEOUT);
    }
enable_timer:
    d->Timer=ExAllocateTimer(Poll,d,EX_TIMER_HIGH_RESOLUTION);
    if(!d->Timer)DPU_START_FAIL(16,STATUS_INSUFFICIENT_RESOURCES);
    d->Vsync=InterlockedCompareExchange(&a->VsyncEnabled,0,0);d->PollBegin=d->LastSample=PreciseTime();

    d->ClockAdded|=Platform.AddedAhb<<1;Platform.AddedAhb=0;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    InterlockedExchange(&d->Enabled,1);SetPoll(d,PreciseTime()+10000);
    KeReleaseSpinLock(&a->QueueLock,old);
    g_DpuDiag.StartStage=17;g_DpuDiag.ClockAdded=d->ClockAdded;
    g_DpuDiag.VsyncHz=d->VsyncHz;g_DpuDiag.Enabled=1;
    return STATUS_SUCCESS;
failed:
    if(d){g_DpuDiag.ClockAdded=d->ClockAdded;g_DpuDiag.VsyncHz=d->VsyncHz;g_DpuDiag.Enabled=d->Enabled;}
    DpuDiagFlush(status);
    if(d)A830DpuStop(a);
    return status;
}
NTSTATUS A830DpuInitialize(PVOID context) {
    A830_ADAPTER *a=context;
    NTSTATUS status=PreparePlatform(a);
    if(NT_SUCCESS(status)){g_DpuDiag.Stage=24;status=QcomGpuScanoutReserveStaging(a);}
    if(NT_SUCCESS(status)){g_DpuDiag.Stage=25;status=Start(a);}
    if(NT_SUCCESS(status))g_DpuDiag.Stage=26;
    DpuDiagFlush(status);
    if(!NT_SUCCESS(status)) {
        NTSTATUS restored=RestoreAhb(a);
        if(!NT_SUCCESS(restored))status=restored;
    }
    return status;
}
BOOLEAN A830DpuEnabled(PVOID context) {
    A830_ADAPTER *a=context;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL) {
        A830_DPU *d=a->Dpu;return d && d->Enabled && !d->Stopping;
    }
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    BOOLEAN enabled=d && d->Enabled && !d->Stopping;
    KeReleaseSpinLock(&a->QueueLock,old);return enabled;
}
BOOLEAN A830DpuReferences(PVOID context,ULONGLONG physical) {
    A830_ADAPTER *a=context;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    A830_DPU *d=a->Dpu;
    BOOLEAN referenced=FALSE;
    if(d) {
        LONG64 before=ReadAcquire64(&d->OwnershipSequence);
        referenced=(before&1) || (ULONGLONG)ReadAcquire64(&d->PendingPhysical)==physical ||
            (ULONGLONG)ReadAcquire64(&d->ActivePhysical)==physical || (ULONGLONG)ReadAcquire64(&d->TransactionPhysical)==physical;
        KeMemoryBarrier();if(before!=ReadAcquire64(&d->OwnershipSequence))referenced=TRUE;
    }
    KeReleaseSpinLock(&a->QueueLock,old);return referenced;
}
BOOLEAN A830DpuCanScale(PVOID context) {
    A830_DPU *d=((A830_ADAPTER *)context)->Dpu;
    return d && d->Enabled && !d->Stopping && d->VideoMode && d->ScaleReady;
}
NTSTATUS A830DpuQueueScaled(PVOID context,ULONGLONG physical,ULONG pitch,ULONGLONG address,ULONG format,BOOLEAN hdr,ULONGLONG presentId,ULONG srcWidth,ULONG srcHeight) {
    A830_DPU *d=((A830_ADAPTER *)context)->Dpu;
    if(!d || !d->Enabled || d->Stopping || d->TransactionState==4)return STATUS_DEVICE_NOT_READY;
    if(!srcWidth || !srcHeight) {
        srcWidth=d->Adapter->DisplayInfo.Width;srcHeight=d->Adapter->DisplayInfo.Height;
    }
    BOOLEAN native=(srcWidth==d->Adapter->DisplayInfo.Width && srcHeight==d->Adapter->DisplayInfo.Height);
    if(!native && !d->ScaleReady)return STATUS_NOT_SUPPORTED;
    if(!A830ScanoutFormat(format) || !physical || physical>MAXULONG || pitch<srcWidth*4 || pitch>0xffffu ||
       (ULONGLONG)pitch*srcHeight>MAXULONG-physical)return STATUS_INVALID_PARAMETER;

    InterlockedIncrement64(&d->OwnershipSequence);InterlockedIncrement64(&d->Queued);
    InterlockedIncrement64(&d->StatQueueCount);
    d->PendingAddress=address;d->PendingPresentId=presentId;d->PendingPitch=pitch;
    d->PendingSrcW=srcWidth;d->PendingSrcH=srcHeight;
    InterlockedExchange64(&d->PendingPhysical,(LONG64)physical);
    d->PendingFormat=format;d->PendingHdr=hdr;KeMemoryBarrier();
    InterlockedIncrement64(&d->Queued);InterlockedIncrement64(&d->OwnershipSequence);
    if(d->VideoMode && !d->Changing && !ReadAcquire(&d->PanelSleeping) && !d->TransactionState) {
        AdvanceTransaction(d);
    }
    if(!ReadAcquire(&d->PanelSleeping)) {
        InterlockedExchange(&d->Kick,1);A830WakeDisplay(d->Adapter);
    }
    return STATUS_SUCCESS;
}
NTSTATUS A830DpuQueue(PVOID context,ULONGLONG physical,ULONG pitch,ULONGLONG address,ULONG format,BOOLEAN hdr,ULONGLONG presentId) {
    A830_ADAPTER *a=(A830_ADAPTER *)context;
    return A830DpuQueueScaled(context,physical,pitch,address,format,hdr,presentId,a->DisplayInfo.Width,a->DisplayInfo.Height);
}
NTSTATUS A830DpuSetPointerShape(PVOID context,const DXGKARG_SETPOINTERSHAPE *p) {
    A830_ADAPTER *a=(A830_ADAPTER *)context;
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping || !d->CursorReady)return STATUS_NOT_SUPPORTED;
    if(ReadAcquire(&a->DisplayRotation)!=1)return STATUS_NOT_SUPPORTED;
    /* 仅原生分辨率或全屏无黑边模式接管硬件光标；其余情况平滑回退软件光标 */
    if(!p || !p->Flags.Color || p->Flags.Monochrome || p->Flags.MaskedColor ||
       !p->pPixels || !p->Width || !p->Height || p->Width>256 || p->Height>256)return STATUS_NOT_SUPPORTED;
    ULONG nextIdx=(d->CursorActiveIdx^1u)&1u;
    PUCHAR dst=d->CursorBuf[nextIdx].Cpu;
    if(!dst)return STATUS_NOT_SUPPORTED;
    ULONG dstPitch=(p->Width*4u+255u)&~255u;
    const UCHAR *src=(const UCHAR *)p->pPixels;
    /* 将 Windows 非预乘 BGRA8888 转为预乘 BGRA8888，匹配 DPU Stage 6 混合方程 0x40000600 */
    for(ULONG y=0;y<p->Height;y++) {
        const UCHAR *srow=src+(SIZE_T)y*p->Pitch;
        UCHAR *drow=dst+(SIZE_T)y*dstPitch;
        for(ULONG x=0;x<p->Width;x++) {
            ULONG b=srow[x*4+0],g=srow[x*4+1],r=srow[x*4+2],al=srow[x*4+3];
            drow[x*4+0]=(UCHAR)((b*al+127u)/255u);
            drow[x*4+1]=(UCHAR)((g*al+127u)/255u);
            drow[x*4+2]=(UCHAR)((r*al+127u)/255u);
            drow[x*4+3]=(UCHAR)al;
        }
    }
    KeMemoryBarrier();
    d->CursorActiveIdx=nextIdx;
    d->CursorW=p->Width;d->CursorH=p->Height;d->CursorPitch=dstPitch;
    d->CursorHotX=(LONG)p->XHot;d->CursorHotY=(LONG)p->YHot;
    d->CursorHasShape=TRUE;
    InterlockedExchange(&d->CursorDirty,1);
    InterlockedExchange(&d->Kick,1);
    A830WakeDisplay(a);
    return STATUS_SUCCESS;
}
NTSTATUS A830DpuSetPointerPosition(PVOID context,const DXGKARG_SETPOINTERPOSITION *p) {
    A830_ADAPTER *a=(A830_ADAPTER *)context;
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping || !d->CursorReady)return STATUS_NOT_SUPPORTED;
    if(ReadAcquire(&a->DisplayRotation)!=1)return STATUS_NOT_SUPPORTED;
    if(!p)return STATUS_INVALID_PARAMETER;
    d->CursorVisible=(p->Flags.Visible!=0);
    if(d->CursorVisible) {
        ULONG sw=(ULONG)ReadAcquire(&a->SourceWidth),sh=(ULONG)ReadAcquire(&a->SourceHeight);
        if(!sw || sw>a->DisplayInfo.Width)sw=a->DisplayInfo.Width;
        if(!sh || sh>a->DisplayInfo.Height)sh=a->DisplayInfo.Height;
        d->CursorX=(LONG)((LONGLONG)p->X*a->DisplayInfo.Width/sw);
        d->CursorY=(LONG)((LONGLONG)p->Y*a->DisplayInfo.Height/sh);
    }
    InterlockedExchange(&d->CursorDirty,1);
    InterlockedExchange(&d->Kick,1);
    A830WakeDisplay(a);
    return STATUS_SUCCESS;
}
VOID A830DpuEnableVsync(PVOID context,BOOLEAN enabled) {
    A830_ADAPTER *a=context;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL) {

        A830_DPU *d=a->Dpu;
        if(d && !d->Stopping && InterlockedExchange(&d->Vsync,enabled)!=enabled && enabled)
            InterlockedExchange(&d->Kick,1);
        return;
    }
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    if(d && !d->Stopping) {
        if(InterlockedExchange(&d->Vsync,enabled)!=enabled && enabled)SetPoll(d,PreciseTime()+10000);
    }
    KeReleaseSpinLock(&a->QueueLock,old);
}
VOID A830DpuRestoreRegisters(PVOID context) {
    A830_DPU *d=((A830_ADAPTER *)context)->Dpu;
    if(!d || !d->Enabled || d->Restored)return;
    RestoreTransaction(d);
    ULONG cursorMask=DpuCursorProgram(d,TRUE);
    DpuScaleRestore(d);
    for(ULONG i=0;i<d->PipeCount;i++) {
        Write(d,d->Pipes[i].Base+0x14,d->Pipes[i].OriginalAddress);
        Write(d,d->Pipes[i].Base+0x24,d->Pipes[i].OriginalStride);
        Write(d,d->Pipes[i].Base+0x30,d->Pipes[i].OriginalFormat);Write(d,d->Pipes[i].Base+0x34,d->Pipes[i].OriginalUnpack);
        for(ULONG j=1;j<RTL_NUMBER_OF(d->Pipes[i].OriginalColor);j++)Write(d,d->Pipes[i].Base+0x700+j*4,d->Pipes[i].OriginalColor[j]);
        Write(d,d->Pipes[i].Base+0x700,d->Pipes[i].OriginalColor[0]);
    }
    if(cursorMask && d->CtlCount) {
        d->TransactionFlushMask=cursorMask;
        KeMemoryBarrier();
        for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask|(i==0?cursorMask:0));
    } else {
        Flush(d);
    }
}
typedef struct { A830_ADAPTER *Adapter;A830_DPU *Dpu;BOOLEAN Retire; } DPU_STOP_ACCESS;
static BOOLEAN StopAccess(PVOID context) {
    DPU_STOP_ACCESS *access=context;
    if(access->Adapter->Dpu!=access->Dpu)return FALSE;
    if(access->Retire)access->Adapter->Dpu=NULL;
    else InterlockedExchange(&access->Dpu->Stopping,1);
    return TRUE;
}
static NTSTATUS SynchronizeStop(A830_ADAPTER *a,A830_DPU *d,BOOLEAN retire) {
    DPU_STOP_ACCESS access={a,d,retire};BOOLEAN result=FALSE;

    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,StopAccess,&access,0,&result);
    KeReleaseSpinLock(&a->QueueLock,old);
    return NT_SUCCESS(status)?(result?STATUS_SUCCESS:STATUS_DEVICE_BUSY):status;
}
NTSTATUS A830DpuStop(PVOID context) {
    A830_ADAPTER *a=context;A830_DPU *d=a->Dpu;
    g_DpuDiag.StopStage=1;
    if(!d){g_DpuDiag.Enabled=0;g_DpuDiag.StopStage=8;DpuDiagFlushStop(STATUS_SUCCESS);return RestoreAhb(a);}
    if(d->Enabled && (d->VsyncHz || d->VideoDfps) && A830RefreshRate(a)!=120) {
        NTSTATUS restored=A830DpuSetRefresh(a,120);
        if(!NT_SUCCESS(restored)){g_DpuDiag.StopStage=2;DpuDiagFlushStop(restored);return restored;}
    }
    NTSTATUS stopped=SynchronizeStop(a,d,FALSE);
    if(!NT_SUCCESS(stopped)){g_DpuDiag.StopStage=3;DpuDiagFlushStop(stopped);return stopped;}
    if(d->Timer){ExDeleteTimer(d->Timer,TRUE,TRUE,NULL);d->Timer=NULL;}
    RestoreTransaction(d);
    if(d->Enabled && !d->Restored && !ReadAcquire(&d->PanelSleeping)) {
        A830DpuRestoreRegisters(a);

        ULONG frame=TxFrame(d);ULONGLONG end=KeQueryInterruptTime()+1000000;
        LARGE_INTEGER delay;delay.QuadPart=-10000;
        while(KeQueryInterruptTime()<end && (TxFrame(d)==frame || !FlushComplete(d)))
            KeDelayExecutionThread(KernelMode,FALSE,&delay);

        if(TxFrame(d)==frame || !FlushComplete(d)){g_DpuDiag.StopStage=4;DpuDiagFlushStop(STATUS_IO_TIMEOUT);return STATUS_IO_TIMEOUT;}
        d->Restored=TRUE;
    }
    NTSTATUS released=ReleaseClocks(d);
    if(!NT_SUCCESS(released)){g_DpuDiag.StopStage=5;DpuDiagFlushStop(released);return released;}
    stopped=SynchronizeStop(a,d,TRUE);
    if(!NT_SUCCESS(stopped)){g_DpuDiag.StopStage=6;DpuDiagFlushStop(stopped);return stopped;}
    g_DpuDiag.ClockAdded=d->ClockAdded;g_DpuDiag.VsyncHz=d->VsyncHz;g_DpuDiag.Enabled=0;
    g_DpuDiag.StopStage=7;DpuDiagFlushStop(STATUS_SUCCESS);
    if(d->Registers)MmUnmapIoSpace(d->Registers,DPU_REGISTER_BYTES);
    if(d->Smmu)MmUnmapIoSpace(d->Smmu,0x1000);
    for(ULONG i=0;i<2;i++){if(d->Dsi[i])MmUnmapIoSpace(d->Dsi[i],PAGE_SIZE);GpuFree(&d->CursorBuf[i]);}
    ExFreePoolWithTag(d,GPU_TAG);return RestoreAhb(a);
}

/* ============================================================================
 * 一加平板 2 Pro (erhai) 双链路 DSI0+DSI1 面板真休眠 + 双 INTF 停扫与唤醒
 * 对拍 SM8750 DPU 12.0 + NT36532 双路视频模式硬件序列
 * ============================================================================ */
#define DSI_CTRL          0x004u
#define DSI_STATUS0       0x008u
#define DSI_CMD_DMA_CTRL  0x03cu
#define DSI_DMA_LENGTH    0x04cu
#define DSI_TRIG_CTRL     0x084u
#define DSI_TRIG_DMA      0x090u
#define DSI_INTR_CTRL     0x110u
#define DSI_SW_RESET      0x118u
#define DSI_CLK_CTRL      0x11cu
#define DSI_TPG_CTRL      0x15cu
#define DSI_TPG_FIFO      0x17cu
#define DSI_FIFO_RESET    0x1ecu
#define DSI_DMA_CTRL1     0x390u

#define DSI_CTRL_ENABLE   1u
#define DSI_CTRL_VIDEO    (1u<<1)
#define DSI_CTRL_CMD      (1u<<2)
#define DSI_CTRL_RUN      (DSI_CTRL_ENABLE|DSI_CTRL_VIDEO|DSI_CTRL_CMD)
#define DSI_INT_ENABLES   0xa222aa02u
#define DSI_RESET_CLOCKS  (0x23fu|(1u<<8)|(1u<<11)|(1u<<21))

#define INTF1_BASE        0x35000u
#define INTF2_BASE        0x36000u
#define INTF_EN           0x000u
#define INTF_CONFIG       0x004u
#define INTF_HSYNC_CTL    0x008u
#define INTF_VSYNC_PERIOD 0x00cu
#define INTF_DISP_VEND    0x024u
#define INTF_FRAME_COUNT  0x0acu
#define INTF_LINE_COUNT   0x0b0u
#define INTF_PROG_FETCH   0x170u
#define INTF_STATUS       0x26cu

#define CTL_TOP           0x014u
#define CTL_FLUSH         0x018u
#define CTL_START         0x01cu
#define CTL_SW_RESET      0x030u
#define CTL_INTF_ACTIVE   0x0f4u
#define CTL_INTF_FLUSH    0x110u
#define CTL_LAYER_ACTIVE  0x130u
#define CTL_INTF_MASTER   0x134u

static VOID DpuSleepMs(ULONG ms) {
    LARGE_INTEGER d;
    d.QuadPart=-(LONGLONG)ms*10000LL;
    KeDelayExecutionThread(KernelMode,FALSE,&d);
}
static ULONG DpuReadPanelSleepModeReg(VOID) {
    ULONG mode=0u; /* 默认 0: 仅关双 KTZ8868 背光，不碰 DSI/INTF 硬件停扫，确保 100% 秒亮无黑屏 */
    UNICODE_STRING path,name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key=NULL;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION)+8];
    ULONG len=0;
    RtlInitUnicodeString(&path,L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    InitializeObjectAttributes(&oa,&path,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    if(NT_SUCCESS(ZwOpenKey(&key,KEY_QUERY_VALUE,&oa))) {
        RtlInitUnicodeString(&name,L"ErhaiPanelSleepMode");
        if(NT_SUCCESS(ZwQueryValueKey(key,&name,KeyValuePartialInformation,buf,sizeof(buf),&len))) {
            PKEY_VALUE_PARTIAL_INFORMATION info=(PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if(info->Type==REG_DWORD && info->DataLength==sizeof(ULONG)) {
                ULONG v=*(PULONG)info->Data;
                if(v<=2u)mode=v;
            }
        }
        ZwClose(key);
    }
    return mode;
}
static VOID DpuFlushPanelSleepDiag(A830_DPU *d,ULONG mode,ULONG on,ULONG step,ULONG err) {
    if(!d || KeGetCurrentIrql()!=PASSIVE_LEVEL)return;
    d->PanelLastStep=step;d->PanelLastErr=err;
    ULONG pack[12]={
        mode,on,step,err,
        d->PanelOffCount,d->PanelOnCount,d->PanelFailCount,
        (d->PanelDcsAsleep?1u:0u)|(d->PanelEnginesStopped?2u:0u)|(ReadAcquire(&d->PanelSleeping)?4u:0u),
        d->Dsi[0]?READ_REGISTER_ULONG((PULONG)(d->Dsi[0]+DSI_CTRL)):0,
        d->Dsi[1]?READ_REGISTER_ULONG((PULONG)(d->Dsi[1]+DSI_CTRL)):0,
        d->Registers?Read(d,INTF1_BASE+INTF_STATUS):0,
        d->Registers?Read(d,INTF2_BASE+INTF_STATUS):0
    };
    UNICODE_STRING path,name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key=NULL;
    RtlInitUnicodeString(&path,L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    InitializeObjectAttributes(&oa,&path,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    if(NT_SUCCESS(ZwOpenKey(&key,KEY_SET_VALUE,&oa))) {
        RtlInitUnicodeString(&name,L"ErhaiPanelSleepDiag");
        if(NT_SUCCESS(ZwSetValueKey(key,&name,0,REG_BINARY,pack,sizeof(pack))))ZwFlushKey(key);
        ZwClose(key);
    }
}
static __inline ULONG DsiRd(A830_DPU *d,ULONG l,ULONG off) {
    return READ_REGISTER_ULONG((PULONG)(d->Dsi[l]+off));
}
static __inline VOID DsiWr(A830_DPU *d,ULONG l,ULONG off,ULONG v) {
    WRITE_REGISTER_ULONG((PULONG)(d->Dsi[l]+off),v);
}
typedef struct { ULONG ctrl,dma,dma1,len,intr,tpg,trig; } DSI_LINK_SAVED;
static VOID DpuRestoreDcsLink(A830_DPU *d,ULONG l,const DSI_LINK_SAVED *k,BOOLEAN clearFifo) {
    DsiWr(d,l,DSI_INTR_CTRL,(k->intr&DSI_INT_ENABLES)|1u);
    DsiWr(d,l,DSI_TPG_CTRL,0);
    if(clearFifo) {
        DsiWr(d,l,DSI_FIFO_RESET,1);
        KeStallExecutionProcessor(1);
        DsiWr(d,l,DSI_FIFO_RESET,0);
    }
    DsiWr(d,l,DSI_CMD_DMA_CTRL,k->dma);
    DsiWr(d,l,DSI_DMA_CTRL1,k->dma1);
    DsiWr(d,l,DSI_DMA_LENGTH,k->len);
    DsiWr(d,l,DSI_CTRL,k->ctrl);
    KeMemoryBarrier();
}
static NTSTATUS DpuSendDcs(A830_DPU *d,UCHAR cmd,BOOLEAN commandOnly) {
    DSI_LINK_SAVED saved[2];
    for(ULONG l=0;l<2;l++) {
        saved[l].ctrl=DsiRd(d,l,DSI_CTRL);
        saved[l].dma=DsiRd(d,l,DSI_CMD_DMA_CTRL);
        saved[l].dma1=DsiRd(d,l,DSI_DMA_CTRL1);
        saved[l].len=DsiRd(d,l,DSI_DMA_LENGTH);
        saved[l].intr=DsiRd(d,l,DSI_INTR_CTRL);
        saved[l].tpg=DsiRd(d,l,DSI_TPG_CTRL);
        saved[l].trig=DsiRd(d,l,DSI_TRIG_CTRL);
        if(commandOnly) {
            if((saved[l].ctrl&DSI_CTRL_RUN)!=(DSI_CTRL_ENABLE|DSI_CTRL_CMD))return STATUS_INVALID_DEVICE_STATE;
        } else {
            if((saved[l].ctrl&(DSI_CTRL_ENABLE|DSI_CTRL_VIDEO))!=(DSI_CTRL_ENABLE|DSI_CTRL_VIDEO))return STATUS_INVALID_DEVICE_STATE;
        }
        if(saved[l].tpg!=0 || (saved[l].trig&7u)!=4u)return STATUS_DEVICE_BUSY;
    }
    ULONG busyMask=2u|(commandOnly?8u:0u);
    ULONGLONG end=PreciseTime()+200000ULL; /* 20ms */
    for(ULONG l=0;l<2;l++) {
        while(DsiRd(d,l,DSI_STATUS0)&busyMask) {
            if(PreciseTime()>=end)return (NTSTATUS)0xE00000E1u; /* STATUS0 busy timeout */
            KeStallExecutionProcessor(100);
        }
    }
    ULONG word0=0x80050000u|(ULONG)cmd;
    for(ULONG l=0;l<2;l++) {
        DsiWr(d,l,DSI_INTR_CTRL,(saved[l].intr&DSI_INT_ENABLES)|1u);
        DsiWr(d,l,DSI_CTRL,saved[l].ctrl|DSI_CTRL_CMD);
        DsiWr(d,l,DSI_TPG_CTRL,0x30006u);
        DsiWr(d,l,DSI_TPG_FIFO,word0);
        DsiWr(d,l,DSI_TPG_FIFO,0u);
        DsiWr(d,l,DSI_CMD_DMA_CTRL,(saved[l].dma&~0xC4000000u)|0x14000000u); /* FROM_FB | LOW_POWER */
        DsiWr(d,l,DSI_DMA_CTRL1,saved[l].dma1&~2u);
        DsiWr(d,l,DSI_DMA_LENGTH,4u);
    }
    KeMemoryBarrier();
    /* 若硬件未设 BLOCK_DMA_WITHIN_FRAME (bit12)，等待 INTF1 行计数器进入前廊 (front porch) */
    if(!commandOnly && (!(saved[0].trig&(1u<<12)) || !(saved[1].trig&(1u<<12)))) {
        ULONG htot=Read(d,INTF1_BASE+INTF_HSYNC_CTL)>>16;
        ULONG vtot=htot?(Read(d,INTF1_BASE+INTF_VSYNC_PERIOD)/htot):0;
        ULONG vend=htot?((Read(d,INTF1_BASE+INTF_DISP_VEND)+1u)/htot):0;
        if(vtot>vend+6u) {
            ULONGLONG fpEnd=PreciseTime()+500000ULL;
            BOOLEAN hit=FALSE;
            while(PreciseTime()<fpEnd) {
                ULONG line=Read(d,INTF1_BASE+INTF_LINE_COUNT)&0xffffu;
                if(line>=vend+1u && line<=vtot-4u){hit=TRUE;break;}
                KeStallExecutionProcessor(10);
            }
            if(!hit) {
                for(ULONG l=0;l<2;l++)DpuRestoreDcsLink(d,l,&saved[l],TRUE);
                return (NTSTATUS)0xE00000E2u; /* front porch wait timeout */
            }
        }
    }
    KIRQL oldIrql=PASSIVE_LEVEL;
    if(!commandOnly)KeRaiseIrql(DISPATCH_LEVEL,&oldIrql);
    DsiWr(d,0,DSI_TRIG_DMA,1u);
    DsiWr(d,1,DSI_TRIG_DMA,1u);
    KeMemoryBarrier();
    if(!commandOnly)KeLowerIrql(oldIrql);

    BOOLEAN done[2]={FALSE,FALSE};
    end=PreciseTime()+500000ULL; /* 50ms */
    for(;;) {
        for(ULONG l=0;l<2;l++)if(!done[l] && (DsiRd(d,l,DSI_INTR_CTRL)&1u))done[l]=TRUE;
        if(done[0] && done[1])break;
        if(PreciseTime()>=end)break;
        DpuSleepMs(1);
    }
    /* 无论是否超时均恢复寄存器并清空 TPG_CTRL，避免单次超时导致后续永久 STATUS_DEVICE_BUSY */
    for(ULONG l=0;l<2;l++)DpuRestoreDcsLink(d,l,&saved[l],TRUE);
    return (done[0] && done[1])?STATUS_SUCCESS:(NTSTATUS)(0xE00000E3u|(done[0]?0x10u:0u)|(done[1]?0x20u:0u));
}
static BOOLEAN DpuTimingQuiescent(A830_DPU *d) {
    ULONG f[2],ln[2];
    for(ULONG i=0;i<2;i++) {
        ULONG b=INTF1_BASE+i*0x1000u;
        if(Read(d,b+INTF_STATUS)&1u)return FALSE;
        f[i]=Read(d,b+INTF_FRAME_COUNT);
        ln[i]=Read(d,b+INTF_LINE_COUNT);
        if(f[i]==MAXULONG || ln[i]==MAXULONG)return FALSE;
    }
    KeStallExecutionProcessor(100);
    for(ULONG i=0;i<2;i++) {
        ULONG b=INTF1_BASE+i*0x1000u;
        if((Read(d,b+INTF_STATUS)&1u) || Read(d,b+INTF_FRAME_COUNT)!=f[i] || Read(d,b+INTF_LINE_COUNT)!=ln[i])
            return FALSE;
    }
    return TRUE;
}
static BOOLEAN DpuWaitCtlFlush(A830_DPU *d,ULONG mask,ULONG timeoutUs) {
    ULONG ctl=d->Ctls[0].Base;
    ULONGLONG end=PreciseTime()+(ULONGLONG)timeoutUs*10ULL;
    while(Read(d,ctl+CTL_FLUSH)&mask) {
        if(PreciseTime()>=end)return FALSE;
        DpuSleepMs(1);
    }
    return TRUE;
}
static BOOLEAN DpuResetCtl(A830_DPU *d) {
    ULONG ctl=d->Ctls[0].Base;
    if(Read(d,ctl+CTL_FLUSH) || (Read(d,ctl+CTL_SW_RESET)&1u) || !DpuTimingQuiescent(d))return FALSE;
    Write(d,ctl+CTL_SW_RESET,1u);KeMemoryBarrier();
    ULONGLONG end=PreciseTime()+20000ULL; /* 2ms */
    while(Read(d,ctl+CTL_SW_RESET)&1u) {
        if(PreciseTime()>=end)return FALSE;
        KeStallExecutionProcessor(50);
    }
    return Read(d,ctl+CTL_TOP)==d->SavedCtlTop &&
           (Read(d,ctl+CTL_LAYER_ACTIVE)&0xffu)==(d->SavedCtlLayerActive&0xffu);
}
static BOOLEAN DpuSubmitRoute(A830_DPU *d,ULONG active,ULONG master) {
    ULONG ctl=d->Ctls[0].Base;
    Write(d,ctl+CTL_INTF_ACTIVE,active);
    Write(d,ctl+CTL_INTF_MASTER,master);
    KeMemoryBarrier();
    if(Read(d,ctl+CTL_INTF_ACTIVE)!=active || Read(d,ctl+CTL_INTF_MASTER)!=master)return FALSE;
    Write(d,ctl+CTL_INTF_FLUSH,0x6u);
    Write(d,ctl+CTL_FLUSH,0x80000000u);
    KeMemoryBarrier();
    Write(d,ctl+CTL_START,1u);KeMemoryBarrier();
    if(!DpuWaitCtlFlush(d,MAXULONG,40000))return FALSE;
    return Read(d,ctl+CTL_INTF_ACTIVE)==active && Read(d,ctl+CTL_INTF_MASTER)==master;
}
static BOOLEAN DpuProgramFetch(A830_DPU *d,BOOLEAN enable) {
    for(ULONG i=0;i<2;i++) {
        if(!(d->SavedIntfConfig[i]&(1u<<31)))continue;
        ULONG b=INTF1_BASE+i*0x1000u;
        ULONG cfg=enable?d->SavedIntfConfig[i]:(d->SavedIntfConfig[i]&~(1u<<31));
        if(enable)Write(d,b+INTF_PROG_FETCH,d->SavedIntfProgFetch[i]);
        Write(d,b+INTF_CONFIG,cfg);KeMemoryBarrier();
        if(Read(d,b+INTF_CONFIG)!=cfg)return FALSE;
    }
    return TRUE;
}
static BOOLEAN DpuResetDsiHosts(A830_DPU *d) {
    if(Read(d,INTF1_BASE+INTF_EN) || Read(d,INTF2_BASE+INTF_EN) || !DpuTimingQuiescent(d))return FALSE;
    for(ULONG l=0;l<2;l++)DsiWr(d,l,DSI_CTRL,d->SavedDsiCtrl[l]&~DSI_CTRL_RUN);
    for(ULONG l=0;l<2;l++)DsiWr(d,l,DSI_CLK_CTRL,d->SavedDsiClkCtrl[l]|DSI_RESET_CLOCKS);
    KeMemoryBarrier();
    for(ULONG l=0;l<2;l++) {
        DsiWr(d,l,DSI_SW_RESET,1u);KeMemoryBarrier();
        KeStallExecutionProcessor(1);
        DsiWr(d,l,DSI_SW_RESET,0u);KeMemoryBarrier();
        if(DsiRd(d,l,DSI_SW_RESET)!=0 || (DsiRd(d,l,DSI_STATUS0)&(2u|8u))) {
            for(ULONG k=0;k<2;k++)DsiWr(d,k,DSI_CLK_CTRL,d->SavedDsiClkCtrl[k]);
            return FALSE;
        }
    }
    for(ULONG l=0;l<2;l++)DsiWr(d,l,DSI_CLK_CTRL,d->SavedDsiClkCtrl[l]);
    KeMemoryBarrier();
    return TRUE;
}
static BOOLEAN DpuSetDsiMode(A830_DPU *d,BOOLEAN commandOnly) {
    for(ULONG l=0;l<2;l++) {
        /* 恢复视频模式时清除 DSI_CTRL_CMD (videoOnly)，确保下次视频模式下发 DCS 能干净重激活命令引擎 */
        ULONG ctrl=commandOnly?((d->SavedDsiCtrl[l]&~DSI_CTRL_VIDEO)|DSI_CTRL_CMD):(d->SavedDsiCtrl[l]&~DSI_CTRL_CMD);
        DsiWr(d,l,DSI_CTRL,ctrl);KeMemoryBarrier();
        if(DsiRd(d,l,DSI_CTRL)!=ctrl)return FALSE;
    }
    return TRUE;
}
static BOOLEAN DpuStartEnginesLocked(A830_DPU *d) {
    ULONG ctl=d->Ctls[0].Base;
    ULONG active=Read(d,ctl+CTL_INTF_ACTIVE),master=Read(d,ctl+CTL_INTF_MASTER);
    BOOLEAN handedOff=(active==0x4u && master==0u);
    if(handedOff) {
        if(!DpuResetCtl(d))return FALSE;
    }
    if(!DpuProgramFetch(d,TRUE))return FALSE;
    if(handedOff) {
        if(!DpuSubmitRoute(d,d->SavedCtlIntfActive,d->SavedCtlIntfMaster))return FALSE;
    } else {
        Write(d,ctl+CTL_INTF_FLUSH,0x6u);
        Write(d,ctl+CTL_FLUSH,0x80000000u);
        KeMemoryBarrier();
    }
    BOOLEAN on1=(Read(d,INTF1_BASE+INTF_STATUS)&1u)!=0;
    BOOLEAN on2=(Read(d,INTF2_BASE+INTF_STATUS)&1u)!=0;
    Write(d,INTF1_BASE+0x0a8u,3u);
    Write(d,INTF2_BASE+0x0a8u,3u);
    KeMemoryBarrier();
    if(!on1 && !on2) {
        KIRQL oldIrql;KeRaiseIrql(DISPATCH_LEVEL,&oldIrql);
        Write(d,INTF1_BASE+INTF_EN,1u);
        Write(d,INTF2_BASE+INTF_EN,1u);
        KeMemoryBarrier();
        KeLowerIrql(oldIrql);
    } else {
        if(!(Read(d,INTF1_BASE+INTF_EN)&1u))Write(d,INTF1_BASE+INTF_EN,1u);
        if(!(Read(d,INTF2_BASE+INTF_EN)&1u))Write(d,INTF2_BASE+INTF_EN,1u);
        KeMemoryBarrier();
    }
    ULONGLONG end=PreciseTime()+500000ULL; /* 50ms */
    BOOLEAN ok=FALSE;
    while(PreciseTime()<end) {
        if((Read(d,INTF1_BASE+INTF_STATUS)&1u) && (Read(d,INTF2_BASE+INTF_STATUS)&1u)){ok=TRUE;break;}
        DpuSleepMs(1);
    }
    if(!ok)return FALSE;
    if(!handedOff && !DpuWaitCtlFlush(d,0x80000000u,60000))return FALSE;
    return TRUE;
}
static BOOLEAN SetSleepGateAccess(PVOID context) {
    A830_DPU *d=context;
    InterlockedExchange(&d->PanelSleeping,1);
    return TRUE;
}
static BOOLEAN ClearSleepGateAccess(PVOID context) {
    A830_DPU *d=context;
    InterlockedExchange(&d->PanelSleeping,0);
    return TRUE;
}
BOOLEAN A830DpuEnginesStopped(PVOID context) {
    A830_ADAPTER *a=context;
    A830_DPU *d=a?a->Dpu:NULL;
    return d && d->PanelEnginesStopped;
}
NTSTATUS A830DpuPanelPower(PVOID context,BOOLEAN on) {
    A830_ADAPTER *a=context;
    if(!a || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_SUCCESS;
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping || !d->VideoMode || !d->VideoDfps || !d->Dsi[0] || !d->Dsi[1] || d->CtlCount!=1)
        return STATUS_SUCCESS;

    ULONG mode=DpuReadPanelSleepModeReg();
    if(!on) {
        if(d->PanelDcsAsleep || mode==0u)return STATUS_SUCCESS;
        ULONG ctl=d->Ctls[0].Base;
        ULONG active=Read(d,ctl+CTL_INTF_ACTIVE),master=Read(d,ctl+CTL_INTF_MASTER);
        if(active!=0x6u || master!=0x2u) {
            DpuFlushPanelSleepDiag(d,mode,0,1,STATUS_INVALID_DEVICE_STATE);
            return STATUS_SUCCESS;
        }
        /* 先立睡眠门控并取消 DPU VSync 定时器，避免睡眠期间发生寄存器竞争 */
        BOOLEAN res=FALSE;KIRQL old;
        KeAcquireSpinLock(&a->QueueLock,&old);
        a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,SetSleepGateAccess,d,0,&res);
        if(d->Timer){ExCancelTimer(d->Timer,NULL);d->PollDue=0;}
        KeReleaseSpinLock(&a->QueueLock,old);

        if(!DpuWaitCtlFlush(d,MAXULONG,40000)) {
            d->PanelFailCount++;
            DpuFlushPanelSleepDiag(d,mode,0,2,STATUS_IO_TIMEOUT);
            goto abort_off;
        }
        /* Step 1: DCS 0x28 Display Off -> 20ms */
        NTSTATUS st=DpuSendDcs(d,0x28u,FALSE);
        if(!NT_SUCCESS(st)) {
            d->PanelFailCount++;
            DpuFlushPanelSleepDiag(d,mode,0,3,(ULONG)st);
            goto abort_off;
        }
        DpuSleepMs(20);
        /* Step 2: DCS 0x10 Sleep In -> 100ms */
        st=DpuSendDcs(d,0x10u,FALSE);
        if(!NT_SUCCESS(st)) {
            d->PanelFailCount++;
            (VOID)DpuSendDcs(d,0x29u,FALSE);DpuSleepMs(10);
            DpuFlushPanelSleepDiag(d,mode,0,4,(ULONG)st);
            goto abort_off;
        }
        DpuSleepMs(100);
        d->PanelDcsAsleep=TRUE;

        if(mode>=2u) {
            /* Step 3: 停 INTF1 -> 复位 CTL -> 交接 INTF2 -> 停 INTF2 -> 停 PROG_FETCH */
            d->SavedCtlTop=Read(d,ctl+CTL_TOP);
            d->SavedCtlLayerActive=Read(d,ctl+CTL_LAYER_ACTIVE);
            d->SavedCtlIntfActive=active;
            d->SavedCtlIntfMaster=master;
            for(ULONG i=0;i<2;i++) {
                ULONG b=INTF1_BASE+i*0x1000u;
                d->SavedIntfConfig[i]=Read(d,b+INTF_CONFIG);
                d->SavedIntfProgFetch[i]=Read(d,b+INTF_PROG_FETCH);
                d->SavedDsiCtrl[i]=DsiRd(d,i,DSI_CTRL);
                d->SavedDsiClkCtrl[i]=DsiRd(d,i,DSI_CLK_CTRL);
            }
            Write(d,INTF1_BASE+INTF_EN,0u);KeMemoryBarrier();
            ULONGLONG end=PreciseTime()+400000ULL;
            BOOLEAN stopped=FALSE;
            while(PreciseTime()<end) {
                if(!((Read(d,INTF1_BASE+INTF_STATUS)|Read(d,INTF2_BASE+INTF_STATUS))&1u)){stopped=TRUE;break;}
                DpuSleepMs(1);
            }
            if(!stopped || !DpuResetCtl(d) || !DpuSubmitRoute(d,0x4u,0u)) {
                d->PanelFailCount++;
                DpuFlushPanelSleepDiag(d,mode,0,5,STATUS_IO_TIMEOUT);
                DpuStartEnginesLocked(d);
                goto off_done;
            }
            Write(d,INTF2_BASE+INTF_EN,0u);KeMemoryBarrier();
            end=PreciseTime()+400000ULL;stopped=FALSE;
            while(PreciseTime()<end) {
                if(!(Read(d,INTF2_BASE+INTF_STATUS)&1u)){stopped=TRUE;break;}
                DpuSleepMs(1);
            }
            if(!stopped || !DpuTimingQuiescent(d) || !DpuProgramFetch(d,FALSE)) {
                d->PanelFailCount++;
                DpuFlushPanelSleepDiag(d,mode,0,6,STATUS_IO_TIMEOUT);
                DpuStartEnginesLocked(d);
                goto off_done;
            }
            d->PanelEnginesStopped=TRUE;
        }
off_done:
        d->PanelOffCount++;
        DpuFlushPanelSleepDiag(d,mode,0,99,STATUS_SUCCESS);
        return STATUS_SUCCESS;

abort_off:
        KeAcquireSpinLock(&a->QueueLock,&old);
        a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,ClearSleepGateAccess,d,0,&res);
        if(d->Vsync)SetPoll(d,PreciseTime()+10000);
        KeReleaseSpinLock(&a->QueueLock,old);
        return STATUS_SUCCESS;
    }

    /* 亮屏唤醒路径 */
    if(!d->PanelDcsAsleep && !d->PanelEnginesStopped && !ReadAcquire(&d->PanelSleeping))
        return STATUS_SUCCESS;

    BOOLEAN wasStopped=d->PanelEnginesStopped;
    NTSTATUS st=STATUS_SUCCESS;
    if(wasStopped) {
        if(!DpuResetDsiHosts(d)) {
            d->PanelFailCount++;
            DpuFlushPanelSleepDiag(d,mode,1,11,STATUS_IO_DEVICE_ERROR);
        }
        if(!DpuSetDsiMode(d,TRUE)) {
            d->PanelFailCount++;
            DpuFlushPanelSleepDiag(d,mode,1,12,STATUS_IO_DEVICE_ERROR);
        }
    }
    if(d->PanelDcsAsleep) {
        st=DpuSendDcs(d,0x11u,wasStopped);
        if(NT_SUCCESS(st)) {
            DpuSleepMs(120);
            st=DpuSendDcs(d,0x29u,wasStopped);
            if(NT_SUCCESS(st))DpuSleepMs(10);
            else {d->PanelFailCount++;DpuFlushPanelSleepDiag(d,mode,1,14,(ULONG)st);}
        } else {
            d->PanelFailCount++;DpuFlushPanelSleepDiag(d,mode,1,13,(ULONG)st);
        }
    }
    if(wasStopped) {
        if(!NT_SUCCESS(st))(VOID)DpuResetDsiHosts(d);
        (VOID)DpuSetDsiMode(d,FALSE);
        if(!DpuStartEnginesLocked(d)) {
            d->PanelFailCount++;
            DpuFlushPanelSleepDiag(d,mode,1,15,STATUS_IO_TIMEOUT);
        }
        d->PanelEnginesStopped=FALSE;
    }
    d->PanelDcsAsleep=FALSE;
    d->LastFrame=TxFrame(d);d->LastEdge=0;
    BOOLEAN res=FALSE;KIRQL old;
    KeAcquireSpinLock(&a->QueueLock,&old);
    a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,ClearSleepGateAccess,d,0,&res);
    if(d->Vsync || ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied))SetPoll(d,PreciseTime()+10000);
    KeReleaseSpinLock(&a->QueueLock,old);
    d->PanelOnCount++;
    DpuFlushPanelSleepDiag(d,mode,1,99,(ULONG)st);
    return STATUS_SUCCESS;
}

/* ============================================================================
 * 一加平板 2 Pro (erhai) DPU 12.0 外接 DisplayPort 独立扫描输出管线
 * 1:1 移植自 yzddmr6/onepluspad-2pro-macos v0.16.0 (Sm8750Dpu/DpuOutput.h)
 * 硬件隔离：CTL1(0x16000) + LM4/LM5(0x48000/0x49000) + MERGE_3D_2(0x50000) +
 *          DMA0/DMA1(0x24000/0x26000) + INTF0(0x34000)，与内置双 DSI 零冲突。
 * ============================================================================ */
#define EXT_CTL_BASE         0x16000u  /* CTL1 */
#define EXT_INTF_BASE        0x34000u  /* INTF0 (DP0) */
#define EXT_DMA0_BASE        0x24000u  /* DMA0 (id=0, flush=11, active=0) */
#define EXT_DMA1_BASE        0x26000u  /* DMA1 (id=1, flush=12, active=1) */
#define EXT_LM4_BASE         0x48000u  /* LM4 (flush=10) */
#define EXT_LM5_BASE         0x49000u  /* LM5 (flush=20) */
#define EXT_MERGE3D_BASE     0x50000u  /* MERGE_3D_2 (pair 2 for LM4+LM5) */
#define EXT_TOP_DP_PHY_SEL   0x00460u

#define EXT_SSPP_SRC_SIZE    0x000u
#define EXT_SSPP_SRC_XY      0x008u
#define EXT_SSPP_OUT_SIZE    0x00cu
#define EXT_SSPP_OUT_XY      0x010u
#define EXT_SSPP_SRC0_ADDR   0x014u
#define EXT_SSPP_SRC1_ADDR   0x018u
#define EXT_SSPP_SRC2_ADDR   0x01cu
#define EXT_SSPP_SRC3_ADDR   0x020u
#define EXT_SSPP_YSTRIDE0    0x024u
#define EXT_SSPP_YSTRIDE1    0x028u
#define EXT_SSPP_SRC_FORMAT  0x030u
#define EXT_SSPP_UNPACK      0x034u
#define EXT_SSPP_OP_MODE     0x038u
#define EXT_SSPP_CONST_COLOR 0x03cu
#define EXT_SSPP_FETCH_CFG   0x048u
#define EXT_SSPP_DANGER_LUT  0x060u
#define EXT_SSPP_SAFE_LUT    0x064u
#define EXT_SSPP_QOS_CTRL    0x06cu
#define EXT_SSPP_CREQ_LUT0   0x074u
#define EXT_SSPP_CREQ_LUT1   0x078u
#define EXT_SSPP_PIX_EXT0    0x100u
#define EXT_SSPP_PIX_EXT1    0x110u
#define EXT_SSPP_PIX_EXT2    0x120u
#define EXT_SSPP_CDP_CNTL    0x134u
#define EXT_SSPP_UBWC_ERR    0x138u
#define EXT_SSPP_MULTIRECT   0x170u

#define EXT_LM_OP_MODE       0x000u
#define EXT_LM_OUT_SIZE      0x004u
#define EXT_LM_BG_SRC_SEL    0x014u
#define EXT_LM_BORDER0       0x01cu
#define EXT_LM_BORDER1       0x020u
#define EXT_LM_STAGE0_BLEND  0x040u
#define EXT_LM_STAGE0_FG     0x044u
#define EXT_LM_STAGE0_ALPHA  0x048u

#define EXT_CTL_MERGE3D_ACT  0x0e4u
#define EXT_CTL_DSC_ACT      0x0e8u
#define EXT_CTL_FETCH_ACT    0x0fcu
#define EXT_CTL_MERGE3D_FL   0x100u
#define EXT_CTL_PIPE_ACT     0x12cu

typedef struct _DPU_EXT_COPY_REQ {
    BOOLEAN          Valid;
    ULONGLONG        Queued;
    ULONGLONG        Epoch;
    A830_ALLOCATION *Allocation;
    ULONGLONG        SegOffset;
    ULONG            SrcPitch, SrcWidth, SrcHeight, Format;
    ULONGLONG        WddmAddress, PresentId;
} DPU_EXT_COPY_REQ;

typedef struct _DPU_EXT_STATE {
    BOOLEAN          Initialized;
    /* Accessed only in the display interrupt serialization domain. A
       direct flip invalidates older work, not a newer queued copy. */
    ULONGLONG        Epoch;
    volatile LONG    Running;
    A830_ADAPTER    *Adapter;
    ULONG            Width, Height, Mixers, PartWidth, RefreshHz;
    ULONG            Stride;
    PVOID            StageCpu[2];
    ULONGLONG        StagePhys[2];
    SIZE_T           StageBytes;
    ULONG            StageCount;
    ULONG            StageIndex;
    BOOLEAN          HasFrame;
    /* DIRQL 安全异步拷贝通道（仅外接激活时启用，退出时回收） */
    DPU_EXT_COPY_REQ PendingCopy;
    KEVENT           CopyWake;
    KDPC             CopyWakeDpc;
    volatile LONG    CopyStop;
    HANDLE           CopyThreadHandle;
} DPU_EXT_STATE;

static DPU_EXT_STATE g_DpuExt;
static volatile LONG ExtLatches, ExtCheck;
static volatile LONG ExtTake, ExtNoMap, ExtCopied, ExtStarts;
static volatile LONG ExtReplace,ExtDirect,ExtBulk,ExtCached,ExtOver,ExtOps,ExtPeak;
static volatile LONG64 ExtCopyTime,ExtQueueTime;
void A830R5Copy(ULONG *v) {
    v[0]=ReadAcquire(&ExtTake); v[1]=ReadAcquire(&ExtNoMap);
    v[2]=ReadAcquire(&ExtCopied); v[3]=ReadAcquire(&ExtStarts);
}
ULONG A830R4Latches(void) {return (ULONG)ReadAcquire(&ExtLatches);}
ULONG A830R4Check(void) {return (ULONG)ReadAcquire(&ExtCheck);}

static VOID DpuExtWakeDpcFn(PKDPC dpc, PVOID ctx, PVOID a1, PVOID a2) {
    UNREFERENCED_PARAMETER(dpc); UNREFERENCED_PARAMETER(a1); UNREFERENCED_PARAMETER(a2);
    DPU_EXT_STATE *e = (DPU_EXT_STATE *)ctx;
    KeSetEvent(&e->CopyWake, IO_NO_INCREMENT, FALSE);
}

static VOID DpuExtEnsureInit(VOID) {
    if (!g_DpuExt.Initialized) {
        KeInitializeEvent(&g_DpuExt.CopyWake, SynchronizationEvent, FALSE);
        KeInitializeDpc(&g_DpuExt.CopyWakeDpc, DpuExtWakeDpcFn, &g_DpuExt);
        g_DpuExt.Initialized = TRUE;
    }
}

static ULONG DpuExtPathFlushMask(ULONG mixers) {
    ULONG mask = (1u << 10) | (1u << 11) | (1u << 17) | (1u << 23) | (1u << 31);
    if (mixers == 2u) mask |= (1u << 20) | (1u << 12);
    return mask;
}

static VOID DpuExtProgramPipeCommon(A830_DPU *d, ULONG pipeBase, ULONG formatVal, ULONG unpackVal) {
    Write(d, pipeBase + EXT_SSPP_SRC1_ADDR, 0u);
    Write(d, pipeBase + EXT_SSPP_SRC2_ADDR, 0u);
    Write(d, pipeBase + EXT_SSPP_SRC3_ADDR, 0u);
    Write(d, pipeBase + EXT_SSPP_YSTRIDE1, 0u);
    Write(d, pipeBase + EXT_SSPP_MULTIRECT, 0u);
    Write(d, pipeBase + EXT_SSPP_CONST_COLOR, 0u);
    Write(d, pipeBase + EXT_SSPP_SRC_FORMAT, formatVal);
    Write(d, pipeBase + EXT_SSPP_UNPACK, unpackVal);
    Write(d, pipeBase + EXT_SSPP_OP_MODE, 1u << 31);
    Write(d, pipeBase + EXT_SSPP_FETCH_CFG, 0x00000087u);
    Write(d, pipeBase + EXT_SSPP_QOS_CTRL, 0x00000001u);
    Write(d, pipeBase + EXT_SSPP_DANGER_LUT, 0x0003ffffu);
    Write(d, pipeBase + EXT_SSPP_SAFE_LUT, 0x0000fe00u);
    Write(d, pipeBase + EXT_SSPP_CREQ_LUT0, 0x22335777u);
    Write(d, pipeBase + EXT_SSPP_CREQ_LUT1, 0x00112222u);
    Write(d, pipeBase + EXT_SSPP_CDP_CNTL, 0x00000009u);
    Write(d, pipeBase + EXT_SSPP_UBWC_ERR, 1u << 31);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT0 + 0u, 0u);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT0 + 4u, 0u);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT1 + 0u, 0u);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT1 + 4u, 0u);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT2 + 0u, 0u);
    Write(d, pipeBase + EXT_SSPP_PIX_EXT2 + 4u, 0u);
}

static VOID DpuExtFreeStaging(VOID) {
    for (ULONG i = 0; i < 2; i++) {
        if (g_DpuExt.StageCpu[i]) {
            MmFreeContiguousMemory(g_DpuExt.StageCpu[i]);
            g_DpuExt.StageCpu[i] = NULL;
            g_DpuExt.StagePhys[i] = 0;
        }
    }
    g_DpuExt.StageBytes = 0;
    g_DpuExt.StageCount = 0;
}

static BOOLEAN DpuExtEnsureStaging(ULONG width, ULONG height) {
    ULONG stride = (width * 4u + 255u) & ~255u;
    SIZE_T need = (SIZE_T)stride * height;
    if (g_DpuExt.StageCount >= 1u && g_DpuExt.StageCpu[0] && g_DpuExt.StageBytes >= need) {
        g_DpuExt.Stride = stride;
        return TRUE;
    }
    DpuExtFreeStaging();
    PHYSICAL_ADDRESS lo = {0}, hi = {0}, bound = {0};
    hi.QuadPart = 0xFFFFFFFFULL; /* <4GiB，与 DPU 32 位地址寄存器和 SMMU 兼容 */
    ULONG allocated = 0;
    for (ULONG i = 0; i < 2; i++) {
        PVOID cpu = MmAllocateContiguousMemorySpecifyCacheNode(need, lo, hi, bound, MmWriteCombined, MM_ANY_NODE_OK);
        if (!cpu) break;
        RtlZeroMemory(cpu, need);
        g_DpuExt.StageCpu[i] = cpu;
        g_DpuExt.StagePhys[i] = (ULONGLONG)MmGetPhysicalAddress(cpu).QuadPart;
        allocated++;
    }
    if (!allocated) {
        DpuExtFreeStaging();
        return FALSE;
    }
    g_DpuExt.StageBytes = need;
    g_DpuExt.StageCount = allocated;
    g_DpuExt.Stride = stride;
    g_DpuExt.StageIndex = 0;
    return TRUE;
}

static VOID DpuExtLatchAddress(A830_DPU *d, ULONGLONG phys, ULONG stride, ULONG format, ULONG mixers) {
    /* BGRA8888 (A8R8G8B8/X8R8G8B8) unpack=0x03020001; RGBA8888 (A8B8G8R8/X8B8G8R8) unpack=0x03000201 */
    ULONG unpack = (format == D3DDDIFMT_A8B8G8R8 || format == D3DDDIFMT_X8B8G8R8) ? 0x03000201u : 0x03020001u;
    ULONG pipeFlush = (1u << 11) | (1u << 17);
    if (mixers == 2u) pipeFlush |= (1u << 12);
    for (ULONG i = 0; i < mixers; i++) {
        ULONG pipeBase = (i == 0) ? EXT_DMA0_BASE : EXT_DMA1_BASE;
        Write(d, pipeBase + EXT_SSPP_SRC0_ADDR, (ULONG)phys);
        Write(d, pipeBase + EXT_SSPP_YSTRIDE0, stride);
        Write(d, pipeBase + EXT_SSPP_SRC_FORMAT, 0x000236ffu);
        Write(d, pipeBase + EXT_SSPP_UNPACK, unpack);
    }
    KeMemoryBarrier();
    Write(d, EXT_CTL_BASE + CTL_FLUSH, pipeFlush);
    InterlockedIncrement(&ExtLatches);
    KeMemoryBarrier();
}

typedef struct _DPU_EXT_SYNC_ARG {
    A830_ADAPTER *Adapter;
    ULONG         Op; /* 1=start, 2=stop, 3=take copy, 4=latch staged, 5=latch direct */
    ULONG         Width, Height, Mixers, PartWidth, RefreshHz, Format;
    ULONGLONG     Phys, WddmAddr, PresentId;
    ULONG         Stride, StageIdx;
    ULONG         PeriodQ12,Frame,Line;
    ULONGLONG     SampleTime;
    DPU_EXT_COPY_REQ Req;
    BOOLEAN       WasRunning;
    NTSTATUS      FlipStatus;
} DPU_EXT_SYNC_ARG;

static BOOLEAN DpuExtSyncAccess(PVOID context) {
    DPU_EXT_SYNC_ARG *arg = (DPU_EXT_SYNC_ARG *)context;
    A830_ADAPTER *a = arg->Adapter;
    if (arg->Op == 1u) {
        ++g_DpuExt.Epoch;
        if(g_DpuExt.PendingCopy.Valid && g_DpuExt.PendingCopy.Allocation)
            InterlockedDecrement(&g_DpuExt.PendingCopy.Allocation->ScanoutReferences);
        g_DpuExt.Adapter   = a;
        g_DpuExt.Width     = arg->Width;
        g_DpuExt.Height    = arg->Height;
        g_DpuExt.Mixers    = arg->Mixers;
        g_DpuExt.PartWidth = arg->PartWidth;
        g_DpuExt.RefreshHz = arg->RefreshHz;
        InterlockedExchange64(&a->ExtClock,(LONG64)(((ULONGLONG)(ULONG)ReadAcquire(&ExtStarts)<<32)|arg->PeriodQ12));
        InterlockedExchange(&ExtPeak,0);
        g_DpuExt.HasFrame  = FALSE;
        RtlZeroMemory(&g_DpuExt.PendingCopy, sizeof(g_DpuExt.PendingCopy));
        /* New stream starts on a constant layer, not the previous desktop. */
        InterlockedExchange64((volatile LONG64 *)&a->ExtScanoutAddress,0);
        InterlockedExchange64((volatile LONG64 *)&a->ExtScanoutPresentId,0);
        InterlockedExchange(&a->R7Initial,1);
        InterlockedExchange(&g_DpuExt.Running, 1);
    } else if (arg->Op == 2u) {
        arg->WasRunning = (InterlockedExchange(&g_DpuExt.Running, 0) != 0);
        if(a)InterlockedExchange64(&a->ExtClock,0);
        arg->Mixers = g_DpuExt.Mixers ? g_DpuExt.Mixers : 1u;
        g_DpuExt.HasFrame = FALSE;
        if (g_DpuExt.PendingCopy.Valid) {
            if (g_DpuExt.PendingCopy.Allocation) {
                InterlockedDecrement(&g_DpuExt.PendingCopy.Allocation->ScanoutReferences);
            }
            RtlZeroMemory(&g_DpuExt.PendingCopy, sizeof(g_DpuExt.PendingCopy));
        }
    } else if (arg->Op == 6u) {
        /* Called only by the DP owner while the rail is held. */
        A830_DPU *d=a->Dpu;
        if(g_DpuExt.Adapter==a && ReadAcquire(&g_DpuExt.Running) &&
           d && d->Enabled && d->Registers && (Read(d,EXT_INTF_BASE+INTF_EN)&1u)) {
            arg->Frame=Read(d,EXT_INTF_BASE+INTF_FRAME_COUNT);
            arg->SampleTime=PreciseTime();
            arg->Line=Read(d,EXT_INTF_BASE+INTF_LINE_COUNT);
        }
    } else if (arg->Op == 3u) {
        arg->Req = g_DpuExt.PendingCopy;
        RtlZeroMemory(&g_DpuExt.PendingCopy, sizeof(g_DpuExt.PendingCopy));
    } else if (arg->Op == 4u || arg->Op == 5u) {
        A830_DPU *d = (a && a->Dpu) ? (A830_DPU *)a->Dpu : NULL;
        if(arg->Op==4u && (arg->Req.Epoch!=g_DpuExt.Epoch || g_DpuExt.Adapter!=a)) {
            if(a)InterlockedIncrement(&a->R12Stale);
            return TRUE;
        }
        if (ReadAcquire(&g_DpuExt.Running) && d && d->Enabled && d->Registers && g_DpuExt.Adapter==a) {
            if(arg->Op==5u) {
                if(arg->Width!=g_DpuExt.Width || arg->Height!=g_DpuExt.Height) {
                    arg->FlipStatus=STATUS_NOT_SUPPORTED;
                    return TRUE;
                }
                ++g_DpuExt.Epoch;
                InterlockedIncrement(&ExtDirect);
                if(g_DpuExt.PendingCopy.Valid) {
                    A830_ALLOCATION *old=g_DpuExt.PendingCopy.Allocation;
                    RtlZeroMemory(&g_DpuExt.PendingCopy,sizeof(g_DpuExt.PendingCopy));
                    if(old)InterlockedDecrement(&old->ScanoutReferences);
                    InterlockedIncrement(&a->R12Stale);
                }
            } else {
                g_DpuExt.StageIndex = arg->StageIdx;
                InterlockedIncrement(&ExtCopied);
            }
            DpuExtLatchAddress(d, arg->Phys, arg->Stride, arg->Format, g_DpuExt.Mixers);
            g_DpuExt.HasFrame = TRUE;
            arg->FlipStatus=STATUS_SUCCESS;
            InterlockedExchange64((volatile LONG64 *)&a->ExtScanoutAddress, (LONG64)arg->WddmAddr);
            InterlockedExchange64((volatile LONG64 *)&a->ExtScanoutPresentId, (LONG64)arg->PresentId);
        }
    }
    return TRUE;
}

/* Full-width totals, before any DPU pixel pairing. */
static ULONG ExtPeriodQ12(ULONG ht,ULONG vt,ULONG khz) {
    if(!khz || !ht || !vt || ht>65535u || vt>65535u)return 0;
    ULONGLONG q=((ULONGLONG)ht*vt*10000ULL*4096ULL+khz/2u)/khz;
    return q>=4096u && q<=MAXULONG ? (ULONG)q : 0;
}
static VOID DpuExtCopyThreadMain(PVOID startContext) {
    A830_ADAPTER *a = (A830_ADAPTER *)startContext;
    while (!InterlockedCompareExchange(&g_DpuExt.CopyStop, 0, 0)) {
        KeWaitForSingleObject(&g_DpuExt.CopyWake, Executive, KernelMode, FALSE, NULL);
        while (!InterlockedCompareExchange(&g_DpuExt.CopyStop, 0, 0) && ReadAcquire(&g_DpuExt.Running)) {
            DPU_EXT_SYNC_ARG take = {0};
            take.Adapter = a;
            take.Op = 3u;
            BOOLEAN syncRes = FALSE;
            if (!NT_SUCCESS(a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle, DpuExtSyncAccess, &take, 0, &syncRes))) break;
            if (!take.Req.Valid) break;
            ULONGLONG begin=PreciseTime();
            InterlockedIncrement(&ExtTake);

            A830_ALLOCATION *alloc = take.Req.Allocation;
            PVOID srcCpu = NULL;
            BOOLEAN srcCached = FALSE;
            if (alloc) {
                if (alloc->Buffer.Cpu) {
                    srcCpu = alloc->Buffer.Cpu;
                    srcCached = alloc->Buffer.Cached;
                } else if (alloc->Buffer.Mdl) {
                    srcCpu = MmGetSystemAddressForMdlSafe(alloc->Buffer.Mdl, NormalPagePriority | MdlMappingNoExecute);
                    srcCached = alloc->Buffer.Cached;
                }
            } else if (a->Memory.Segment.Cpu) {
                SIZE_T needBytes = (SIZE_T)take.Req.SrcPitch * take.Req.SrcHeight;
                if (take.Req.SegOffset <= A830_SEGMENT_BYTES && needBytes <= A830_SEGMENT_BYTES - take.Req.SegOffset) {
                    srcCpu = (PUCHAR)a->Memory.Segment.Cpu + (SIZE_T)take.Req.SegOffset;
                }
            }

            if (!srcCpu) InterlockedIncrement(&ExtNoMap);
            if (srcCpu && g_DpuExt.StageCount >= 1u && g_DpuExt.StageCpu[0]) {
                if (srcCached && alloc && alloc->Buffer.Mdl) {
                    KeFlushIoBuffers(alloc->Buffer.Mdl, TRUE, TRUE);
                    InterlockedIncrement(&ExtCached);
                }
                ULONG idx = (g_DpuExt.StageCount >= 2u) ? (g_DpuExt.StageIndex ^ 1u) : 0u;
                ULONG dstW = g_DpuExt.Width, dstH = g_DpuExt.Height, dstPitch = g_DpuExt.Stride;
                PUCHAR dstBase = (PUCHAR)g_DpuExt.StageCpu[idx];
                ULONGLONG dstPhys = g_DpuExt.StagePhys[idx];
                PCUCHAR srcBase = (PCUCHAR)srcCpu;
                ULONG srcW = take.Req.SrcWidth, srcH = take.Req.SrcHeight, srcPitch = take.Req.SrcPitch;

                if (srcW == dstW && srcH == dstH) {
                    ULONG rowBytes = dstW * 4u;
                    if(srcPitch==rowBytes && dstPitch==rowBytes &&
                       (SIZE_T)dstPitch*dstH<=g_DpuExt.StageBytes &&
                       (g_DpuExt.RefreshHz>75 || (ULONGLONG)dstW*dstH*g_DpuExt.RefreshHz>1920ULL*1080*75)) {
                        RtlCopyMemory(dstBase,srcBase,(SIZE_T)rowBytes*dstH);
                        InterlockedIncrement(&ExtBulk);
                    } else for (ULONG y = 0; y < dstH; y++) {
                        RtlCopyMemory(dstBase + (SIZE_T)y * dstPitch, srcBase + (SIZE_T)y * srcPitch, rowBytes);
                    }
                } else if (srcW && srcH) {
                    for (ULONG y = 0; y < dstH; y++) {
                        ULONG sy = (ULONG)((ULONGLONG)y * srcH / dstH);
                        const ULONG *srow = (const ULONG *)(srcBase + (SIZE_T)sy * srcPitch);
                        ULONG *drow = (ULONG *)(dstBase + (SIZE_T)y * dstPitch);
                        for (ULONG x = 0; x < dstW; x++) {
                            ULONG sx = (ULONG)((ULONGLONG)x * srcW / dstW);
                            drow[x] = srow[sx];
                        }
                    }
                }
                KeMemoryBarrier();

                DPU_EXT_SYNC_ARG latch = {0};
                latch.Adapter   = a;
                latch.Op        = 4u;
                latch.Req.Epoch = take.Req.Epoch;
                latch.Phys      = dstPhys;
                latch.Stride    = dstPitch;
                latch.Format    = take.Req.Format;
                latch.StageIdx  = idx;
                latch.WddmAddr  = take.Req.WddmAddress;
                latch.PresentId = take.Req.PresentId;
                (VOID)a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle, DpuExtSyncAccess, &latch, 0, &syncRes);
                ULONGLONG end=PreciseTime(),cost=end-begin;
                ULONG period=(ULONG)ReadAcquire64(&a->ExtClock);
                InterlockedExchangeAdd64(&ExtCopyTime,(LONG64)cost);
                InterlockedExchangeAdd64(&ExtQueueTime,(LONG64)(begin-take.Req.Queued));
                if(period && end-take.Req.Queued>(period>>12))InterlockedIncrement(&ExtOver);
                if(cost/10u>(ULONG)ReadAcquire(&ExtPeak))InterlockedExchange(&ExtPeak,(LONG)(cost/10u));
                InterlockedIncrement(&ExtOps);
            }

            if (alloc) {
                InterlockedDecrement(&alloc->ScanoutReferences);
            }
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS A830DpuExtStart(PVOID adapter, const A830_DP_MODE *mode) {
    A830_ADAPTER *a = adapter;
    if (!a || !a->Dpu || !mode || !mode->Width || !mode->Height || !mode->PixelKhz) return STATUS_INVALID_PARAMETER;
    A830_DPU *d = a->Dpu;
    if (!d->Enabled || !d->Registers) return STATUS_DEVICE_NOT_READY;
    DpuExtEnsureInit();
    if (ReadAcquire(&g_DpuExt.Running)) A830DpuExtStop(adapter);

    ULONG htotal = mode->Width + mode->Hfp + mode->Hsync + mode->Hbp;
    ULONG vtotal = mode->Height + mode->Vfp + mode->Vsync + mode->Vbp;
    ULONG period=ExtPeriodQ12(htotal,vtotal,mode->PixelKhz);
    if (!period) return STATUS_INVALID_PARAMETER;

    /* 按上游 sm8750DpuMixers：宽度 <= 2560 且行频 <= 575MHz 用 1 个 LM，否则 2 个 LM 分屏 */
    ULONGLONG lineKhz = ((ULONGLONG)mode->PixelKhz * mode->Width / htotal) * 105ULL / 100ULL;
    ULONG mixers = (mode->Width <= 2560u && lineKhz <= 575000ULL) ? 1u : 2u;
    if (mixers == 2u && (mode->Width & 1u)) return STATUS_NOT_SUPPORTED;
    ULONG part = mode->Width / mixers;
    ULONG hz = (ULONG)(((ULONGLONG)mode->PixelKhz * 1000ULL + ((ULONGLONG)htotal * vtotal / 2ULL)) / ((ULONGLONG)htotal * vtotal));
    if (hz < 24u) hz = 60u;

    InterlockedIncrement(&ExtStarts);
    InterlockedExchange(&ExtLatches, 0);
    InterlockedExchange(&ExtCheck, 1);
    // Resolve actual panel CTL addresses; diagnostic slot numbers are not hardware IDs.
    if (!d->CtlCount || !d->PipeCount || (g_DpuDiag.Intfs & 1u) || (g_DpuDiag.Mixers & 0x30u)) return STATUS_DEVICE_BUSY;
    for (ULONG i=0; i<d->CtlCount; ++i)
        if (d->Ctls[i].Base == EXT_CTL_BASE) return STATUS_DEVICE_BUSY;
    for (ULONG i=0; i<d->PipeCount; ++i)
        if (d->Pipes[i].Base == EXT_DMA0_BASE || d->Pipes[i].Base == EXT_DMA1_BASE) return STATUS_DEVICE_BUSY;
    InterlockedExchange(&ExtCheck, 2);
    if (!DpuExtEnsureStaging(mode->Width, mode->Height)) return STATUS_INSUFFICIENT_RESOURCES;
    InterlockedExchange(&ExtCheck, 3);

    /* 清空 LM4 / LM5 全部混合阶段 */
    for (ULONG m = 0; m < mixers; m++) {
        ULONG lmBase = (m == 0) ? EXT_LM4_BASE : EXT_LM5_BASE;
        for (ULONG st = 0; st < 11u; st++) {
            Write(d, lmBase + 0x40u + 0x30u * st + 0x04u, 0xc0c0u);
        }
    }

    ULONG sizeReg = (mode->Height << 16) | part;
    ULONG activePipes = (mixers == 2u) ? 0x3u : 0x1u; /* DMA0 bit0, DMA1 bit1 */
    for (ULONG i = 0; i < mixers; i++) {
        ULONG pipeBase = (i == 0) ? EXT_DMA0_BASE : EXT_DMA1_BASE;
        ULONG lmBase   = (i == 0) ? EXT_LM4_BASE  : EXT_LM5_BASE;
        /* R5: 1080p60 初始暗绿，其余纯黑（kSolidFill = 1<<22），待首个有效画面到达后切为真帧扫描 */
        DpuExtProgramPipeCommon(d, pipeBase, 0x000236ffu | (1u << 22), 0x03020001u);
        if (mode->Width==1920 && mode->Height==1080 && mode->PixelKhz==148500 && htotal==2200 && vtotal==1125)
            Write(d, pipeBase + EXT_SSPP_CONST_COLOR, 0xff004000u);
        Write(d, pipeBase + EXT_SSPP_PIX_EXT0 + 8u, sizeReg);
        Write(d, pipeBase + EXT_SSPP_PIX_EXT1 + 8u, sizeReg);
        Write(d, pipeBase + EXT_SSPP_PIX_EXT2 + 8u, sizeReg);
        Write(d, pipeBase + EXT_SSPP_SRC_SIZE, sizeReg);
        Write(d, pipeBase + EXT_SSPP_SRC_XY, i * part);
        Write(d, pipeBase + EXT_SSPP_OUT_SIZE, sizeReg);
        /* 关键修复：DPU 12.0 source split 模式下 OUT_XY 必须为 i * part（1:1 对齐上游 DpuOutput.h:100），
           否则 4K/2-LM 的右半屏 DMA1 会重叠到左半屏，导致右半屏全黑！ */
        Write(d, pipeBase + EXT_SSPP_OUT_XY, i * part);
        Write(d, lmBase + EXT_LM_OUT_SIZE, sizeReg);
        Write(d, lmBase + EXT_LM_OP_MODE, i ? (1u << 31) : 0u);
        Write(d, lmBase + EXT_LM_BG_SRC_SEL, 0xc0c0u);
        Write(d, lmBase + EXT_LM_BORDER0, 0u);
        Write(d, lmBase + EXT_LM_BORDER1, 0u);
        Write(d, lmBase + EXT_LM_STAGE0_ALPHA, 0x03ff0000u);
        Write(d, lmBase + EXT_LM_STAGE0_BLEND, 0x100u);
        Write(d, lmBase + EXT_LM_STAGE0_FG, (mixers == 2u) ? (0u | (1u << 8)) : 0xc000u);
    }

    /* TOP DP_PHY_INTF_SEL: INTF0 -> PHY0, INTF1 -> PHY1 */
    Write(d, EXT_TOP_DP_PHY_SEL, 1u | (2u << 3) | (1u << 6) | (2u << 9));

    /* INTF0 pixel pairs, matching Sm8750Dpu/DpuOutput.h timing() v1.1.0.
       Refresh was computed above with the original, full-width total. */
    const BOOLEAN wide = mode->Width == 1920 && mode->Height == 1080 && htotal == 2200 && vtotal == 1125 && mode->PixelKhz == 148500;
    ULONG left = mode->Hsync + mode->Hbp;
    ULONG above = mode->Vsync + mode->Vbp;
    ULONG across = ((left + mode->Width - 1u) << 16) | left;
    if (wide) {
        left = (htotal - mode->Width) / 2u;
        htotal = left + mode->Width / 2u;
        above = vtotal - mode->Height;
        across = ((htotal - 1u) << 16) | left;
    }
    ULONG first = above * htotal + left;
    Write(d, EXT_INTF_BASE + 0x008u, (htotal << 16) | (wide ? mode->Hsync / 2u : mode->Hsync));
    Write(d, EXT_INTF_BASE + 0x00cu, vtotal * htotal);
    Write(d, EXT_INTF_BASE + 0x014u, mode->Vsync * htotal);
    Write(d, EXT_INTF_BASE + 0x03cu, across);
    Write(d, EXT_INTF_BASE + 0x01cu, first);
    Write(d, EXT_INTF_BASE + 0x024u, wide ? vtotal * htotal - 1u : (vtotal - mode->Vfp) * htotal - 1u - mode->Hfp);
    Write(d, EXT_INTF_BASE + 0x040u, across);
    Write(d, EXT_INTF_BASE + 0x02cu, first);
    Write(d, EXT_INTF_BASE + 0x034u, first + mode->Height * htotal - 1u);
    Write(d, EXT_INTF_BASE + 0x044u, 0u);
    Write(d, EXT_INTF_BASE + 0x048u, 0xffu);
    Write(d, EXT_INTF_BASE + 0x04cu, 0u);
    Write(d, EXT_INTF_BASE + 0x050u, ((mode->VsyncLow ? 1u : 0u) << 1) | (mode->HsyncLow ? 1u : 0u));
    Write(d, EXT_INTF_BASE + 0x0a8u, 3u);
    Write(d, EXT_INTF_BASE + 0x090u, 0x213fu);
    Write(d, EXT_INTF_BASE + 0x060u, (1u << 4) | (wide ? 1u : 0u));
    Write(d, EXT_INTF_BASE + 0x064u, across);
    Write(d, EXT_INTF_BASE + 0x068u, 0u);
    ULONG missing = (above < 24u) ? (24u - above) : 0u;
    ULONG early = wide ? 0u : ((missing < mode->Vfp) ? missing : mode->Vfp);
    if (early) Write(d, EXT_INTF_BASE + 0x170u, (vtotal - early) * htotal + 1u);
    ULONG cfg = (Read(d, EXT_INTF_BASE + 0x004u) & ~(1u << 31)) | (1u << 29) | (1u << 30) | (early ? (1u << 31) : 0u);
    Write(d, EXT_INTF_BASE + 0x004u, cfg);

    /* INTF0_MUX -> PINGPONG4 (LM4) & MERGE_3D_2 */
    Write(d, EXT_INTF_BASE + 0x25cu, (Read(d, EXT_INTF_BASE + 0x25cu) & ~0xfu) | 4u);
    Write(d, EXT_MERGE3D_BASE + 0x004u, (mixers == 2u) ? 3u : 0u);
    if (mixers != 2u) Write(d, EXT_MERGE3D_BASE + 0x000u, 0u);

    /* CTL1 路由与启动 */
    Write(d, EXT_CTL_BASE + CTL_TOP, 0xf0000000u);
    Write(d, EXT_CTL_BASE + CTL_INTF_ACTIVE, 1u << 0);
    Write(d, EXT_CTL_BASE + EXT_CTL_DSC_ACT, 0u);
    Write(d, EXT_CTL_BASE + EXT_CTL_MERGE3D_ACT, (mixers == 2u) ? (1u << 2) : 0u);
    Write(d, EXT_CTL_BASE + CTL_LAYER_ACTIVE, ((mixers == 2u) ? 3u : 1u) << 4);
    Write(d, EXT_CTL_BASE + EXT_CTL_FETCH_ACT, activePipes);
    Write(d, EXT_CTL_BASE + EXT_CTL_PIPE_ACT, activePipes);
    Write(d, EXT_CTL_BASE + EXT_CTL_MERGE3D_FL, 1u << 2);
    Write(d, EXT_CTL_BASE + CTL_INTF_FLUSH, 1u << 0);
    KeMemoryBarrier();
    Write(d, EXT_CTL_BASE + CTL_FLUSH, DpuExtPathFlushMask(mixers));
    KeMemoryBarrier();
    Write(d, EXT_INTF_BASE + INTF_EN, 1u);
    KeMemoryBarrier();

    /* 在显示中断锁下原子发布运行态，确保与 DIRQL SetVidPnSourceAddress 完全互斥 */
    DPU_EXT_SYNC_ARG pub = {0};
    pub.Adapter   = a;
    pub.Op        = 1u;
    pub.Width     = mode->Width;
    pub.Height    = mode->Height;
    pub.Mixers    = mixers;
    pub.PartWidth = part;
    pub.RefreshHz = hz;
    pub.PeriodQ12 = period;
    BOOLEAN syncRes = FALSE;
    NTSTATUS publishStatus=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle, DpuExtSyncAccess, &pub, 0, &syncRes);

    if (!NT_SUCCESS(publishStatus) || !syncRes || !ReadAcquire(&g_DpuExt.Running)) {
        InterlockedExchange(&ExtCheck, 4);
        Write(d, EXT_INTF_BASE + INTF_EN, 0u);
        KeMemoryBarrier();
        A830DpuExtStop(adapter);
        return STATUS_UNSUCCESSFUL;
    }
    if (wide) {
        // A running flag is not proof of scanout. Check both counters and the first flush.
        ULONG panel = TxFrame(d), ext = Read(d, EXT_INTF_BASE + 0xacu);
        ULONG reason = 5;
        for (ULONG i=0; i<40; ++i) {
            DpuSleepMs(1);
            if (TxFrame(d)==panel) continue;
            reason = 6;
            if (Read(d, EXT_INTF_BASE + 0xacu)==ext) continue;
            reason = 7;
            if (!(Read(d, EXT_CTL_BASE + CTL_FLUSH) & DpuExtPathFlushMask(mixers))) {reason=0;break;}
        }
        if (reason) {
            InterlockedExchange(&ExtCheck, reason);
            A830DpuExtStop(adapter);
            return STATUS_IO_TIMEOUT;
        }
    }
    /* 按需拉起 PASSIVE_LEVEL 异步回退拷贝线程（仅处理离散 BO 或镜像缩放帧，直扫帧零唤醒） */
    InterlockedExchange(&g_DpuExt.CopyStop, 0);
    if (!g_DpuExt.CopyThreadHandle) {
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS worker=PsCreateSystemThread(&g_DpuExt.CopyThreadHandle, THREAD_ALL_ACCESS, &oa, NULL, NULL, DpuExtCopyThreadMain, a);
        if (!NT_SUCCESS(worker)) {
            g_DpuExt.CopyThreadHandle=NULL;
            InterlockedExchange(&ExtCheck, 8);
            A830DpuExtStop(adapter);
            return worker;
        }
    }

    InterlockedExchange(&ExtCheck, wide ? 9 : 10);
    InterlockedExchange(&a->ExtWidth, (LONG)mode->Width);
    InterlockedExchange(&a->ExtHeight, (LONG)mode->Height);
    InterlockedExchange(&a->ExtRefreshHz, (LONG)hz);
    A830WakeDisplay(a);
    return STATUS_SUCCESS;
}

VOID A830DpuExtStop(PVOID adapter) {
    A830_ADAPTER *a = adapter;
    DpuExtEnsureInit();

    DPU_EXT_SYNC_ARG stopArg = {0};
    stopArg.Adapter = a;
    stopArg.Op = 2u;
    if (a && a->Dxgk.DeviceHandle && a->Dxgk.DxgkCbSynchronizeExecution) {
        BOOLEAN syncRes = FALSE;
        (VOID)a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle, DpuExtSyncAccess, &stopArg, 0, &syncRes);
    } else {
        DpuExtSyncAccess(&stopArg);
    }

    InterlockedExchange(&g_DpuExt.CopyStop, 1);
    KeSetEvent(&g_DpuExt.CopyWake, IO_NO_INCREMENT, FALSE);
    if (g_DpuExt.CopyThreadHandle) {
        PVOID obj = NULL;
        if (NT_SUCCESS(ObReferenceObjectByHandle(g_DpuExt.CopyThreadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, NULL))) {
            LARGE_INTEGER to; to.QuadPart = -20000000LL;
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, &to);
            ObDereferenceObject(obj);
        }
        ZwClose(g_DpuExt.CopyThreadHandle);
        g_DpuExt.CopyThreadHandle = NULL;
    }

    if (stopArg.WasRunning && a && a->Dpu) {
        A830_DPU *d = a->Dpu;
        ULONG mixers = stopArg.Mixers ? stopArg.Mixers : 1u;
        if (d->Enabled && d->Registers) {
            Write(d, EXT_INTF_BASE + INTF_EN, 0u);
            KeMemoryBarrier();
            for (ULONG ms = 0; ms < 50u && (Read(d, EXT_INTF_BASE + INTF_STATUS) & 1u); ms++) DpuSleepMs(1);
            Write(d, EXT_CTL_BASE + CTL_SW_RESET, 1u);
            for (ULONG us = 0; us < 2000u && (Read(d, EXT_CTL_BASE + CTL_SW_RESET) & 1u); us += 50u) KeStallExecutionProcessor(50);
            for (ULONG m = 0; m < mixers; m++) {
                ULONG lmBase = (m == 0) ? EXT_LM4_BASE : EXT_LM5_BASE;
                for (ULONG st = 0; st < 11u; st++) Write(d, lmBase + 0x40u + 0x30u * st + 0x04u, 0xc0c0u);
            }
            Write(d, EXT_CTL_BASE + CTL_LAYER_ACTIVE, 0u);
            Write(d, EXT_CTL_BASE + EXT_CTL_FETCH_ACT, 0u);
            Write(d, EXT_CTL_BASE + EXT_CTL_PIPE_ACT, 0u);
            Write(d, EXT_INTF_BASE + 0x25cu, Read(d, EXT_INTF_BASE + 0x25cu) | 0xfu);
            Write(d, EXT_MERGE3D_BASE + 0x004u, 0u);
            Write(d, EXT_MERGE3D_BASE + 0x000u, 0u);
            Write(d, EXT_CTL_BASE + EXT_CTL_MERGE3D_ACT, 0u);
            Write(d, EXT_CTL_BASE + CTL_INTF_ACTIVE, 0u);
            Write(d, EXT_CTL_BASE + EXT_CTL_MERGE3D_FL, 1u << 2);
            Write(d, EXT_CTL_BASE + CTL_INTF_FLUSH, 1u << 0);
            KeMemoryBarrier();
            Write(d, EXT_CTL_BASE + CTL_FLUSH, DpuExtPathFlushMask(mixers));
            Write(d, EXT_CTL_BASE + CTL_START, 1u);
            KeMemoryBarrier();
        }
    }
    DpuExtFreeStaging();
}

/* DIRQL 安全零拷贝快路径：在显示中断锁下直接无锁锁存 DMA0/DMA1 物理地址 */
NTSTATUS A830DpuExtFlip(PVOID adapter, ULONGLONG physical, ULONG pitch,
                        ULONG srcWidth, ULONG srcHeight, ULONG format,
                        ULONGLONG wddmAddress, ULONGLONG presentId) {
    A830_ADAPTER *a = adapter;
    if (!a || !a->Dpu) return STATUS_DEVICE_NOT_READY;
    if(!physical || physical>MAXULONG || !srcWidth || !srcHeight || pitch>0xffff ||
       pitch<(ULONGLONG)srcWidth*4u || (ULONGLONG)pitch*srcHeight>0x100000000ULL-physical)
        return STATUS_NOT_SUPPORTED;
    DPU_EXT_SYNC_ARG flip={0};
    flip.Adapter=a;flip.Op=5;flip.Width=srcWidth;flip.Height=srcHeight;
    flip.Phys=physical;flip.Stride=pitch;flip.Format=format;
    flip.WddmAddr=wddmAddress;flip.PresentId=presentId;flip.FlipStatus=STATUS_DEVICE_NOT_READY;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL)DpuExtSyncAccess(&flip);
    else {
        BOOLEAN syncRes=FALSE;
        if(!NT_SUCCESS(a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,DpuExtSyncAccess,&flip,0,&syncRes)) ||
           !syncRes)return STATUS_UNSUCCESSFUL;
    }
    return flip.FlipStatus;
}

typedef struct _DPU_EXT_QUEUE_ARG {
    DPU_EXT_COPY_REQ Req;
} DPU_EXT_QUEUE_ARG;

static BOOLEAN DpuExtQueueSync(PVOID context) {
    DPU_EXT_QUEUE_ARG *arg = (DPU_EXT_QUEUE_ARG *)context;
    if (!ReadAcquire(&g_DpuExt.Running)) {
        if (arg->Req.Allocation) InterlockedDecrement(&arg->Req.Allocation->ScanoutReferences);
        return TRUE;
    }
    if(g_DpuExt.PendingCopy.Valid)InterlockedIncrement(&ExtReplace);
    if (g_DpuExt.PendingCopy.Valid && g_DpuExt.PendingCopy.Allocation) {
        InterlockedDecrement(&g_DpuExt.PendingCopy.Allocation->ScanoutReferences);
    }
    arg->Req.Epoch=g_DpuExt.Epoch;
    arg->Req.Queued=PreciseTime();
    g_DpuExt.PendingCopy = arg->Req;
    return TRUE;
}

/* DIRQL 安全异步入队：严禁锁/映射/整帧拷贝，仅入队待拷贝描述并经 DPC 唤醒 PASSIVE_LEVEL 线程 */
NTSTATUS A830DpuExtQueueCopy(PVOID adapter, PVOID allocation, ULONGLONG segOffset,
                             ULONG srcPitch, ULONG srcWidth, ULONG srcHeight, ULONG format,
                             ULONGLONG wddmAddress, ULONGLONG presentId) {
    A830_ADAPTER *a = adapter;
    A830_ALLOCATION *alloc = (A830_ALLOCATION *)allocation;
    if (!a || !ReadAcquire(&g_DpuExt.Running) || !srcWidth || !srcHeight) return STATUS_SUCCESS;

    if (alloc) InterlockedIncrement(&alloc->ScanoutReferences);
    DPU_EXT_QUEUE_ARG arg;
    RtlZeroMemory(&arg, sizeof(arg));
    arg.Req.Valid       = TRUE;
    arg.Req.Allocation  = alloc;
    arg.Req.SegOffset   = segOffset;
    arg.Req.SrcPitch    = srcPitch;
    arg.Req.SrcWidth    = srcWidth;
    arg.Req.SrcHeight   = srcHeight;
    arg.Req.Format      = format;
    arg.Req.WddmAddress = wddmAddress;
    arg.Req.PresentId   = presentId;

    if (KeGetCurrentIrql() > DISPATCH_LEVEL) {
        DpuExtQueueSync(&arg);
        KeInsertQueueDpc(&g_DpuExt.CopyWakeDpc, NULL, NULL);
    } else {
        BOOLEAN syncRes = FALSE;
        if (!NT_SUCCESS(a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle, DpuExtQueueSync, &arg, 0, &syncRes))) {
            if (alloc) InterlockedDecrement(&alloc->ScanoutReferences);
            return STATUS_UNSUCCESSFUL;
        }
        KeSetEvent(&g_DpuExt.CopyWake, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

BOOLEAN A830DpuExtIsRunning(PVOID adapter) {
    UNREFERENCED_PARAMETER(adapter);
    return ReadAcquire(&g_DpuExt.Running) != 0;
}

ULONG A830DpuExtRefreshHz(PVOID adapter) {
    UNREFERENCED_PARAMETER(adapter);
    return g_DpuExt.RefreshHz ? g_DpuExt.RefreshHz : 60u;
}

void A830ExtSample(PVOID adapter,BOOLEAN powered,ULONGLONG *v) {
    A830_ADAPTER *a=adapter;
    DPU_EXT_SYNC_ARG sample={0};
    sample.Adapter=a;sample.Op=6u;
    BOOLEAN res=FALSE;
    if(powered && ReadAcquire(&g_DpuExt.Running) &&
       NT_SUCCESS(a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,DpuExtSyncAccess,&sample,0,&res)) && res) {
        v[0]=sample.SampleTime;v[1]=sample.Frame;v[2]=sample.Line;
    }
    v[3]=(ULONG)ReadAcquire(&ExtReplace);v[4]=(ULONG)ReadAcquire(&ExtDirect);
    v[5]=(ULONG)ReadAcquire(&ExtBulk);v[6]=(ULONG)ReadAcquire(&ExtCached);
    v[7]=(ULONG)ReadAcquire(&ExtOver);v[8]=(ULONG)ReadAcquire(&ExtOps);
    v[9]=(ULONG)ReadAcquire(&ExtPeak);v[10]=(ULONG)ReadAcquire(&a->ExtMissed);
    v[11]=(ULONGLONG)ReadAcquire64(&ExtCopyTime);v[12]=(ULONGLONG)ReadAcquire64(&ExtQueueTime);
    v[13]=(ULONG)ReadAcquire64(&a->ExtClock);
}
