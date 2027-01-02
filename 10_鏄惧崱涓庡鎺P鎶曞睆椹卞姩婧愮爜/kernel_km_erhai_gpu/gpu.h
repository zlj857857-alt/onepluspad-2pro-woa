#pragma once
#include <ntifs.h>
#include "uapi.h"
#include "../qcom-dvfs.h"
#include "multimedia-power.h"

#define GPU_TAG '083G'
#define GPU_WINDOW 0xE0000
#define GPU_BUFFER_LIMIT GPU_MAX_BUFFER_SIZE
#define GPU_MAX_COMMANDS 256
#define GPU_PERF_LEVELS 16
typedef struct GPU_BO GPU_BO;
struct GPU_BO { PMDL Mdl; PUCHAR Cpu; ULONGLONG Physical,Address; ULONG Size; BOOLEAN Contiguous,Cached,NoLlc; };
typedef struct { GPU_BO Tables; ULONG Used,Bank; ULONGLONG RootGeneration; } GPU_VM;
typedef struct { GPU_BO *Buffer; ULONG Offset,Words; } GPU_COMMAND;
typedef struct { ULONGLONG Address; ULONG Words; } GPU_IB;
typedef VOID (*GPU_SYNCHRONIZE)(PVOID context);
#define GPU_BLACKBOX_SLOTS 32
typedef struct {
    ULONGLONG Time100ns,Submitted,Completed,BusyCounter;
    ULONG Temperature,PerfKhz,PerfIndex,ThermalLimit,Fault,Stage;
    ULONG RbbmStatus,CpRptr,CpWptr,GmuStatus,IrqStatus,IrqMask;
} GPU_BLACKBOX_ENTRY;
typedef struct {
    PUCHAR Registers,Gcc,Rsc,Db,Thermal,LlcBcast,LlcBcastAnd;
    GPU_VM Vm[2];
    GPU_BO Cache,Dummy,Debug,Log,Hfi,Sqe,Aqe,Ring,Memory,Prr,StatusBuffer;
    KEVENT Event;
    GPU_SYNCHRONIZE Synchronize;
    PVOID Host;
    ULONG Stage,Fault,Sequence,WriteIndex,ReadIndex,ClockMask,Gdscr,LlcMask;
    ULONGLONG Submitted;
    KSPIN_LOCK RingLock;
    KMUTEX MappingLock,PowerLock;
    BOOLEAN Online,Powered,GmuResetReleased,Llc;
    ULONG CbBase;
    ULONG SpeedBin,PerfCount,PerfIndex,FixedKhz,MaxKhz;
    ULONG PerfKhz[GPU_PERF_LEVELS],PerfBw[GPU_PERF_LEVELS];
    ULONGLONG PerfLast,BusyLast;
    ULONG ThermalLimit,DownSamples;
    ULONGLONG ThermalAt;
    LONG TemperatureAverage;
    BOOLEAN LastContextValid;
    ULONGLONG LastContextCookie;
    ULONGLONG LastRoot;
    ULONGLONG LastSubmitTime,PendingSince,PendingCompleted,RaisedAt;
    GPU_MULTIMEDIA_RAIL MultimediaRails[2];
    volatile LONG DvfsFailures;
    BOOLEAN DisplayInactive;
    /* 性能与 LLCC v6 硬件遥测（每 2 秒落盘注册表 ErhaiGpuPerfStats） */
    ULONG LastBusyPct,BusySamples,BusySumPct;
    ULONGLONG StatSubmits,StatCtxSwitches,StatPtSwitches,PerfStatsFlushTime;
    ULONG DiagBwVote[3];
    ULONG LlcDiagPre[8],LlcDiagPost[8];
    /* 高频、短窗口黑匣子，供下一次 TDR/设备复位捕获最近 32 个 governor 样本。 */
    GPU_BLACKBOX_ENTRY Blackbox[GPU_BLACKBOX_SLOTS];
    volatile LONG BlackboxWrite;
    ULONGLONG BlackboxFlushTime;
    /* GPU 硬中断状态与自愈兜底诊断（每 2 秒落盘注册表 ErhaiGpuIrqDiag） */
    volatile LONG64 StatIrqRawCalls,StatIrqHandled,StatIrqDirectComplete,StatRetireRescue;
    volatile LONG IrqDegraded,IrqMissStreak;
    ULONG LastRbbmIntStatus,SelfTestIrqDelta;
    /* 共享 TSENS 温控回调通道（对接 qcom_thermal / qcom_cpupwr） */
    PCALLBACK_OBJECT Tsens,ThermalEvents;
    PVOID TsensRegistration,ThermalRegistration;
    volatile LONG ThermalIrq,ThermalDirty,StablePower;
    volatile LONG HostRailsIdle;
    BOOLEAN PanelEnginesStopped;
    volatile LONG VideoHighResActive;
    volatile ULONG HangCause;
    ULONG BusyEma;
    /* 最近一次提交的 IB 元数据，仅在发生 TDR 时落盘 ErhaiGpuHangDiag */
    ULONGLONG LastIbAddr;
    ULONG LastIbWords,LastIbCount;
    /* First VM0 address fault of this hardware start. Published once by
       the interrupt path: 0=empty, 1=writing, 2=readable. Private to KMD. */
    volatile LONG VmFaultState;
    ULONG VmFaultFsr,VmFaultSyn;
    ULONGLONG VmFaultFar,VmFaultTime;
} GPU;
static __forceinline VOID GpuSetFault(GPU *g,ULONG fault) {
    g->Fault=fault;
    if(g->StatusBuffer.Cpu)InterlockedExchange((volatile LONG *)&((GPU_STATUS *)g->StatusBuffer.Cpu)->Fault,(LONG)fault);
}
NTSTATUS GpuBind(GPU *gpu,PHYSICAL_ADDRESS registers,ULONG length);
VOID GpuUnbind(GPU *gpu);
VOID GpuDetachThermal(GPU *gpu);
BOOLEAN GpuInterrupt(GPU *gpu,ULONG index);
VOID GpuDpc(GPU *gpu);
NTSTATUS GpuTimestamp(GPU *gpu,PULONGLONG counter);
ULONG GpuRead(PUCHAR base,ULONG offset);
VOID GpuWrite(PUCHAR base,ULONG offset,ULONG value);
NTSTATUS GpuPoll(PUCHAR base,ULONG offset,ULONG mask,ULONG value,ULONG timeout);
NTSTATUS GpuAllocate(GPU_BO *bo,ULONG size);
NTSTATUS GpuAllocateCached(GPU_BO *bo,ULONG size);
NTSTATUS GpuAllocateContiguous(GPU_BO *bo,ULONG size,MEMORY_CACHING_TYPE cache,ULONGLONG maximum,ULONG boundary);
VOID GpuFree(GPU_BO *bo);
NTSTATUS GpuMap(GPU *gpu,ULONG vm,GPU_BO *bo,ULONGLONG address);
VOID GpuUnmap(GPU *gpu,ULONG vm,GPU_BO *bo);
VOID GpuUnmapBatch(GPU *gpu,ULONG vm,GPU_BO *const *buffers,ULONG count);
NTSTATUS GpuMapRange(GPU *gpu,ULONG vm,ULONGLONG address,ULONGLONG size,GPU_BO *bo,ULONGLONG offset,BOOLEAN zero,BOOLEAN flush);
NTSTATUS GpuFlushMappings(GPU *gpu,ULONG vm);
NTSTATUS GpuMmuStart(GPU *gpu);
VOID GpuMmuStop(GPU *gpu);
NTSTATUS GpuPower(GPU *gpu,BOOLEAN enable);
VOID GpuHostRailsIdle(GPU *gpu,BOOLEAN idle);
VOID GpuHostRailsSetLocked(GPU *gpu,LONG level);
VOID GpuHostRailsSet(GPU *gpu,LONG level);
VOID GpuVoteVideoBus(GPU *gpu,BOOLEAN enable);
BOOLEAN GpuLlc(GPU *gpu,BOOLEAN enable);
VOID GpuLlcFlushGpuSlice(GPU *gpu);
NTSTATUS GpuDb(GPU *gpu,PCSTR name,PULONG address,PULONG auxiliary,PULONG length);
NTSTATUS GpuArc(GPU *gpu,PCSTR primary,PCSTR secondary,ULONG level,PULONG vote);
NTSTATUS GpuRscWrite(GPU *gpu,ULONG address,ULONG value);
NTSTATUS GpuMultimediaPower(GPU *gpu,ULONG owner,BOOLEAN enable);
NTSTATUS GpuMultimediaPowerLevel(GPU *gpu,ULONG owner,BOOLEAN enable,ULONG mxcLevel,ULONG mmcxLevel);
NTSTATUS GpuFirmware(HANDLE directory,PCWSTR name,ULONG maximum,PUCHAR *data,PULONG size);
NTSTATUS GpuStart(GPU *gpu);
VOID GpuStop(GPU *gpu);
NTSTATUS GpuSubmit(GPU *gpu,GPU_BO *bo,ULONG offset,ULONG words);
NTSTATUS GpuSubmitBatch(GPU *gpu,const GPU_COMMAND *entries,ULONG count);
NTSTATUS GpuSubmitContextBatch(GPU *gpu,const GPU_COMMAND *entries,ULONG count,ULONGLONG cookie);
NTSTATUS GpuSubmitRootBatch(GPU *gpu,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie);
NTSTATUS GpuSubmitPreparedBatch(GPU *gpu,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie);
NTSTATUS GpuWait(GPU *gpu,ULONGLONG fence,ULONGLONG timeout);
VOID GpuSmc(ULONGLONG *registers);
NTSTATUS GpuGmuStart(GPU *gpu);
VOID GpuGmuStop(GPU *gpu);
NTSTATUS GpuSetFrequency(GPU *gpu,ULONG index);
VOID GpuGovern(GPU *gpu);
LONG GpuTemperature(GPU *gpu);
static __forceinline ULONG Gr(GPU *g,ULONG word) { return GpuRead(g->Registers,word*4); }
static __forceinline VOID Gw(GPU *g,ULONG word,ULONG value) { GpuWrite(g->Registers,word*4,value); }
static __forceinline VOID Gw64(GPU *g,ULONG word,ULONGLONG value) { Gw(g,word,(ULONG)value);Gw(g,word+1,(ULONG)(value>>32)); }
