#pragma once
#include <ntifs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _A830_DP_MODE {
    ULONG Width, Hfp, Hsync, Hbp;
    ULONG Height, Vfp, Vsync, Vbp;
    ULONG PixelKhz;
    ULONG Refresh16_16;
    BOOLEAN HsyncLow, VsyncLow;
} A830_DP_MODE;

#define A830_DP_MAX_MODES 16

typedef struct _A830_DP_SNAPSHOT {
    BOOLEAN Connected;
    BOOLEAN Streaming;
    BOOLEAN Audio;
    ULONG ModeCount;
    ULONG CurrentMode;
    A830_DP_MODE Modes[A830_DP_MAX_MODES];
    UCHAR RawEdid[512];
    ULONG RawEdidLength;
    ULONG WidthMm, HeightMm;
    CHAR Vendor[4];
    CHAR Name[16];
} A830_DP_SNAPSHOT;

/* 生命周期（与 A830_ADAPTER Start/Stop 同步） */
NTSTATUS A830DpStart(PVOID adapter);
VOID A830DpStop(PVOID adapter);

/* WDDM 查询与控制 */
BOOLEAN A830DpIsConnected(PVOID adapter);
BOOLEAN A830DpGetSnapshot(PVOID adapter, A830_DP_SNAPSHOT *out);
ULONG A830DpCopyEdid(PVOID adapter, ULONG offset, PVOID dst, ULONG maxLen);
VOID A830DpSetActive(PVOID adapter, BOOLEAN active);
BOOLEAN A830DpSelectMode(PVOID adapter, const A830_DP_MODE *mode);
VOID A830DpSetSystemAwake(PVOID adapter, BOOLEAN awake);

/* DPU 外接输出桥接（由 dpu.c 实现，CTL1 + LM4/LM5 + MERGE_3D_2 + DMA0/DMA1 + INTF0） */
NTSTATUS A830DpuExtStart(PVOID adapter, const A830_DP_MODE *mode);
VOID A830DpuExtStop(PVOID adapter);
NTSTATUS A830DpuExtFlip(PVOID adapter, ULONGLONG physical, ULONG pitch,
                        ULONG srcWidth, ULONG srcHeight, ULONG format,
                        ULONGLONG wddmAddress, ULONGLONG presentId);
NTSTATUS A830DpuExtQueueCopy(PVOID adapter, PVOID allocation, ULONGLONG segOffset,
                             ULONG srcPitch, ULONG srcWidth, ULONG srcHeight, ULONG format,
                             ULONGLONG wddmAddress, ULONGLONG presentId);
BOOLEAN A830DpuExtIsRunning(PVOID adapter);
ULONG A830DpuExtRefreshHz(PVOID adapter);

/* WDDM 热插拔回调（由 miniport.c 实现） */
VOID A830MiniportIndicateDpPlug(PVOID adapter, BOOLEAN connected);

#ifdef __cplusplus
}
#endif
