// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus Pad 2 Pro (erhai / SM8750) DisplayPort 1.4 Alt Mode 桥接引擎
// 1:1 移植自 yzddmr6/onepluspad-2pro-macos v0.16.0 (drivers/soc/dp/ + ComboPhy.h)

#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include <stddef.h>

/* 兼容内核无 C++ 标准库环境的 placement new */
inline void *operator new(size_t, void *p) noexcept { return p; }

#include "dp/DpOutput.h"
#include "dp_bridge.h"

extern "C" {
NTSTATUS A830DpPowerRail(PVOID adapter, BOOLEAN on);
BOOLEAN  A830DpuEnabled(PVOID adapter);
void A830R5Route(PVOID adapter, ULONG *v);
void A830R5Copy(ULONG *v);
void A830ExtSample(PVOID adapter,BOOLEAN powered,ULONGLONG *v);
ULONG A830R4Check(void);
ULONG A830R4Latches(void);
}

namespace {

using namespace sm8750dp;

constexpr uint64_t kDispCcPa      = 0x0AF00000ULL;
constexpr uint32_t kDispCcBytes   = 0x9000u;
constexpr uint64_t kQmpPa         = 0x088E8000ULL;
constexpr uint32_t kQmpBytes      = 0x4000u;
constexpr uint64_t kDpPa          = 0x0AF54000ULL;
constexpr uint32_t kDpBytes       = 0x3000u;
constexpr uint64_t kGccPa         = 0x00100000ULL;
constexpr uint32_t kGccBytes      = 0x60000u;
constexpr uint64_t kTcsrPagePa    = 0x0F207000ULL;
constexpr uint32_t kTcsrUsb3Off   = 0x008u; /* 0x0F204008 + 0x3000 = 0x0F207008 */

/* GCC / QMP Combo PHY 偏移（对齐 Sm8750UsbHw.h & ComboPhy.h） */
constexpr uint32_t kGccPhyBcr        = 0x50000u;
constexpr uint32_t kGccPhyCommonBcr  = 0x50008u;
constexpr uint32_t kGccUsb3PhyGdsc   = 0x50018u;
constexpr uint32_t kGccUsb3PhyAux    = 0x39064u;
constexpr uint32_t kGccUsb3PhyComAux = 0x39068u;
constexpr uint32_t kGccUsb3PhyPipe   = 0x3906Cu;
constexpr uint32_t kGccPhyPipeSource = 0x39070u;

constexpr uint32_t kGdscSwCollapse      = 1u << 0;
constexpr uint32_t kGdscHwControl       = 1u << 1;
constexpr uint32_t kGdscSwOverride      = 1u << 2;
constexpr uint32_t kGdscRetainFf        = 1u << 11;
constexpr uint32_t kGdscPowerUpComplete = 1u << 16;
constexpr uint32_t kCbcrClkEnable       = 1u << 0;
constexpr uint32_t kCbcrClkOff          = 1u << 31;

constexpr uint32_t kComMode          = 0x00u;
constexpr uint32_t kComSwReset       = 0x04u;
constexpr uint32_t kComPowerDown     = 0x08u;
constexpr uint32_t kComSwi           = 0x0Cu;
constexpr uint32_t kComTypec         = 0x10u;
constexpr uint32_t kComResetOverride = 0x1Cu;
constexpr uint32_t kPcsStatus        = 0x1E14u;
constexpr uint32_t kPcsPowerDown     = 0x1E40u;
constexpr uint32_t kDpPowerDown      = 0x3C18u;
constexpr uint32_t kDpPowerDownPsr   = 1u << 1;
constexpr uint32_t kModeUsb3         = 1u;
constexpr uint32_t kModeDp           = 2u;
constexpr uint32_t kResetsDp         = 3u << 0;
constexpr uint32_t kResetsUsb3       = 3u << 2;
constexpr uint32_t kResetsAll        = 0x3Fu;

/* 与 sia9177 erhai_fastchg.cpp 严格一致的 USBC DP 通知包 */
typedef struct _ERHAI_USBC_DP_STATE {
    uint32_t Version;
    uint8_t  Lanes;
    uint8_t  Orientation;
    uint8_t  Hpd;
    uint8_t  Mux;
    uint8_t  Pin;
    uint8_t  AuxRouted;
    uint16_t Svid;
    uint32_t Plugs;
    uint32_t Irqs;
} ERHAI_USBC_DP_STATE;

inline uint32_t MmRd32(volatile uint8_t *base, uint32_t off) {
    uint32_t v = *(volatile uint32_t *)(base + off);
    __builtin_arm_dsb(0xD);
    return v;
}
inline void MmWr32(volatile uint8_t *base, uint32_t off, uint32_t val) {
    *(volatile uint32_t *)(base + off) = val;
    __builtin_arm_dsb(0xF);
}

static ULONG ReadDpDwordReg(PCWSTR name, ULONG defVal) {
    ULONG val = defVal;
    RTL_QUERY_REGISTRY_TABLE q[2] = {};
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    q[0].Name = const_cast<PWSTR>(name);
    q[0].EntryContext = &val;
    q[0].DefaultType = REG_DWORD;
    q[0].DefaultData = &defVal;
    q[0].DefaultLength = sizeof(defVal);
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"qcom_gpu", q, nullptr, nullptr))) {
        return val;
    }
    return defVal;
}

static bool ReadDpEnableReg() { return ReadDpDwordReg(L"ErhaiDpEnable", 1u) != 0; }
static ULONG ReadDpTestModeReg() { return ReadDpDwordReg(L"ErhaiDpTestMode", 0u); }

static bool ReadInitialUsbcDpReg(ERHAI_USBC_DP_STATE *out) {
    if (!out) return false;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\UsbcDpStatus");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE hKey = nullptr;
    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_QUERY_VALUE, &oa))) return false;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"StateV1");
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ERHAI_USBC_DP_STATE)];
    ULONG len = 0;
    bool ok = false;
    if (NT_SUCCESS(ZwQueryValueKey(hKey, &name, KeyValuePartialInformation, buf, sizeof(buf), &len))) {
        auto *info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
        if (info->Type == REG_BINARY && info->DataLength == sizeof(ERHAI_USBC_DP_STATE)) {
            RtlCopyMemory(out, info->Data, sizeof(*out));
            ok = (out->Version == 1u);
        }
    }
    ZwClose(hKey);
    return ok;
}

static void SynthesizeEdidFromDisplay(const Sm8750DpDisplay &d, UCHAR edid[128]) {
    RtlZeroMemory(edid, 128);
    for (int i = 1; i < 7; ++i) edid[i] = 0xFF;
    /* 编码真实 3 字母 PNP 厂商码（若缺省回退 "DPT"） */
    auto enc = [](char c) -> ULONG {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        return (c >= 'A' && c <= 'Z') ? (ULONG)(c - 'A' + 1) : 1u;
    };
    const char *v = (d.vendor[0] && d.vendor[1] && d.vendor[2]) ? d.vendor : "DPT";
    ULONG mfg = (enc(v[0]) << 10) | (enc(v[1]) << 5) | enc(v[2]);
    edid[8] = (UCHAR)((mfg >> 8) & 0xFF); edid[9] = (UCHAR)(mfg & 0xFF);
    edid[10] = (UCHAR)(d.product & 0xFF); edid[11] = (UCHAR)(d.product >> 8);
    edid[12] = (UCHAR)(d.serial & 0xFF);  edid[13] = (UCHAR)((d.serial >> 8) & 0xFF);
    edid[14] = (UCHAR)((d.serial >> 16) & 0xFF); edid[15] = (UCHAR)((d.serial >> 24) & 0xFF);
    edid[16] = d.week ? d.week : 1;
    edid[17] = (d.year >= 1990) ? (UCHAR)(d.year - 1990) : 36;
    edid[18] = 1; edid[19] = 4; /* EDID 1.4 */
    edid[20] = 0xA5; /* Digital 8bpc DisplayPort */
    edid[21] = (UCHAR)(d.widthMm ? min((d.widthMm + 5) / 10, 255u) : 60u);
    edid[22] = (UCHAR)(d.heightMm ? min((d.heightMm + 5) / 10, 255u) : 34u);
    edid[23] = 120; edid[24] = 0x06;
    for (int i = 38; i < 54; ++i) edid[i] = 1;

    /* 最多写入 3 个 DTD（首选当前模式，其余按顺序补充），第 4 槽写显示器名描述符 (0xFC) */
    ULONG slot = 0;
    auto writeDtd = [&](const Sm8750DpuTiming &t) {
        if (slot >= 3) return;
        ULONG clk10k = t.pixelKhz / 10u;
        ULONG hblank = t.hfp + t.hsync + t.hbp;
        ULONG vblank = t.vfp + t.vsync + t.vbp;
        if (!clk10k || clk10k > 0xFFFFu || t.width > 0xFFFu || t.height > 0xFFFu ||
            hblank > 0xFFFu || vblank > 0xFFFu || t.hfp > 0x3FFu || t.hsync > 0x3FFu ||
            t.vfp > 0x3Fu || t.vsync > 0x3Fu) return;
        UCHAR *b = edid + 54 + slot * 18;
        b[0] = (UCHAR)(clk10k & 0xFF); b[1] = (UCHAR)((clk10k >> 8) & 0xFF);
        b[2] = (UCHAR)(t.width & 0xFF); b[3] = (UCHAR)(hblank & 0xFF);
        b[4] = (UCHAR)(((t.width >> 8) << 4) | ((hblank >> 8) & 0xF));
        b[5] = (UCHAR)(t.height & 0xFF); b[6] = (UCHAR)(vblank & 0xFF);
        b[7] = (UCHAR)(((t.height >> 8) << 4) | ((vblank >> 8) & 0xF));
        b[8] = (UCHAR)(t.hfp & 0xFF); b[9] = (UCHAR)(t.hsync & 0xFF);
        b[10] = (UCHAR)(((t.vfp & 0xF) << 4) | (t.vsync & 0xF));
        b[11] = (UCHAR)((((t.hfp >> 8) & 3) << 6) | (((t.hsync >> 8) & 3) << 4) |
                        (((t.vfp >> 4) & 3) << 2) | ((t.vsync >> 4) & 3));
        b[17] = (UCHAR)(0x18 | (t.hsyncLow ? 0 : 0x02) | (t.vsyncLow ? 0 : 0x04));
        ++slot;
    };
    if (d.count > 0) {
        unsigned cur = d.current < d.count ? d.current : 0;
        writeDtd(d.modes[cur].timing);
        for (unsigned i = 0; i < d.count && slot < 3; ++i) {
            if (i != cur) writeDtd(d.modes[i].timing);
        }
    }
    /* 第 4 槽写入 Monitor Name (0xFC) */
    {
        UCHAR *b = edid + 54 + 3 * 18;
        b[3] = 0xFC;
        const char *nm = d.name[0] ? d.name : "DisplayPort";
        int j = 0;
        for (; j < 13 && nm[j]; ++j) b[5 + j] = (UCHAR)nm[j];
        if (j < 13) b[5 + j++] = 0x0A;
        for (; j < 13; ++j) b[5 + j] = 0x20;
    }
    UCHAR sum = 0;
    for (int i = 0; i < 127; ++i) sum = (UCHAR)(sum + edid[i]);
    edid[127] = (UCHAR)(0u - sum);
}

struct WinDpContext;

struct WinDpHost {
    WinDpContext *ctx = nullptr;
    volatile uint8_t *dispCc = nullptr;
    volatile uint8_t *qmp    = nullptr;
    volatile uint8_t *dp     = nullptr;
    volatile uint8_t *gcc    = nullptr;
    volatile uint8_t *tcsr   = nullptr;
    bool prepared = false;
    bool phyOwned = false;
    bool railHeld = false;

    /* 截获原始 EDID 缓存（每条连接刷新） */
    uint8_t rawEdid[256] = {};
    uint32_t rawEdidBytes = 0;

    bool prepare();
    void unmapAll();

    uint32_t rd(DpBlock block, uint32_t offset) {
        volatile uint8_t *b = (block == DpBlock::DispCc) ? dispCc : (block == DpBlock::Qmp) ? qmp : dp;
        return b ? MmRd32(b, offset) : 0u;
    }
    void wr(DpBlock block, uint32_t offset, uint32_t value) {
        volatile uint8_t *b = (block == DpBlock::DispCc) ? dispCc : (block == DpBlock::Qmp) ? qmp : dp;
        if (b) MmWr32(b, offset, value);
    }
    void delayUs(unsigned us) {
        if (us < 1000u) {
            KeStallExecutionProcessor(us);
        } else {
            LARGE_INTEGER d;
            d.QuadPart = -(LONGLONG)((us + 999u) / 1000u) * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &d);
        }
    }
    void sleepMs(unsigned ms) {
        LARGE_INTEGER d;
        d.QuadPart = -(LONGLONG)ms * 10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }
    bool wanted();
    bool phy(bool on, uint8_t lanes, bool reverse);
    bool hold();
    bool power(bool on);
    bool scanout(Sm8750DpuOutputOp op, const Sm8750DpuTiming *timing);
    void plugged(const Sm8750DpDisplay &display);
    void unplugged();
    bool soundAsked() { return false; }
    void sound(Sm8750DpSound, const Sm8750DpDisplay &) {}
};

struct WinDpContext {
    PVOID adapter = nullptr;
    bool enabled = true;
    volatile LONG stopping = 0;
    volatile LONG seq = 0;
    volatile LONG lastSeenSeq = 0;

    KSPIN_LOCK lock;
    KEVENT wakeEvent;
    HANDLE threadHandle = nullptr;
    PCALLBACK_OBJECT usbcCb = nullptr;
    PVOID usbcCbReg = nullptr;

    /* 受 lock 保护的输入需求 */
    ERHAI_USBC_DP_STATE usbc = {};
    bool clientActive = true;
    bool systemAwake = true;
    Sm8750DpuTiming desiredMode = {};

    /* 受 lock 保护的输出快照（供 WDDM DDI 读取） */
    A830_DP_SNAPSHOT snap = {};

    WinDpHost host;
    DpOutput<WinDpHost> output;

    WinDpContext(PVOID ad) : adapter(ad), output(host) {
        host.ctx = this;
        KeInitializeSpinLock(&lock);
        KeInitializeEvent(&wakeEvent, SynchronizationEvent, FALSE);
    }
};

bool WinDpHost::prepare() {
    if (prepared) return true;
    auto mapRange = [](uint64_t pa, uint32_t len) -> volatile uint8_t * {
        PHYSICAL_ADDRESS p; p.QuadPart = (LONGLONG)pa;
        return (volatile uint8_t *)MmMapIoSpaceEx(p, len, PAGE_READWRITE | PAGE_NOCACHE);
    };
    dispCc = mapRange(kDispCcPa, kDispCcBytes);
    qmp    = mapRange(kQmpPa, kQmpBytes);
    dp     = mapRange(kDpPa, kDpBytes);
    gcc    = mapRange(kGccPa, kGccBytes);
    tcsr   = mapRange(kTcsrPagePa, PAGE_SIZE);
    if (!dispCc || !qmp || !dp || !gcc || !tcsr) {
        unmapAll();
        return false;
    }
    prepared = true;
    return true;
}

void WinDpHost::unmapAll() {
    if (dispCc) { MmUnmapIoSpace((PVOID)dispCc, kDispCcBytes); dispCc = nullptr; }
    if (qmp)    { MmUnmapIoSpace((PVOID)qmp, kQmpBytes); qmp = nullptr; }
    if (dp)     { MmUnmapIoSpace((PVOID)dp, kDpBytes); dp = nullptr; }
    if (gcc)    { MmUnmapIoSpace((PVOID)gcc, kGccBytes); gcc = nullptr; }
    if (tcsr)   { MmUnmapIoSpace((PVOID)tcsr, PAGE_SIZE); tcsr = nullptr; }
    prepared = false;
}

bool WinDpHost::wanted() {
    if (!ctx || InterlockedCompareExchange(&ctx->stopping, 0, 0)) return false;
    return InterlockedCompareExchange(&ctx->seq, 0, 0) == InterlockedCompareExchange(&ctx->lastSeenSeq, 0, 0);
}

bool WinDpHost::hold() {
    if (!ctx || !ctx->adapter) return false;
    return A830DpuEnabled(ctx->adapter) != FALSE;
}

bool WinDpHost::power(bool on) {
    if (on && !prepared && !prepare()) return false;
    if (!prepared) return true;
    if (on && !railHeld) {
        if (!NT_SUCCESS(A830DpPowerRail(ctx->adapter, TRUE))) return false;
        railHeld = true;
    } else if (!on && railHeld) {
        (void)A830DpPowerRail(ctx->adapter, FALSE);
        railHeld = false;
    }
    return true;
}

bool WinDpHost::phy(bool on, uint8_t lanes, bool reverse) {
    if (!prepared && !prepare()) return false;
    auto clkOn = [&](uint32_t off) -> bool {
        MmWr32(gcc, off, MmRd32(gcc, off) | kCbcrClkEnable);
        for (int i = 0; i < 1000; ++i) {
            if ((MmRd32(gcc, off) & kCbcrClkOff) == 0) return true;
            delayUs(10);
        }
        return false;
    };
    if (!on) {
        if (!phyOwned) return true;
        if ((MmRd32(gcc, kGccUsb3PhyAux) & kCbcrClkOff) == 0 &&
            (MmRd32(gcc, kGccUsb3PhyComAux) & kCbcrClkOff) == 0) {
            MmWr32(qmp, kDpPowerDown, kDpPowerDownPsr);
        }
        phyOwned = false;
        return true;
    }

    const bool four = (lanes == 4u);
    /* 确保 TCSR 参考时钟与 USB3/DP PHY GDSC + AUX/COM_AUX 时钟已开启 */
    MmWr32(tcsr, kTcsrUsb3Off, MmRd32(tcsr, kTcsrUsb3Off) | 1u);
    uint32_t gdscVal = MmRd32(gcc, kGccUsb3PhyGdsc);
    bool phyWasUp = ((MmRd32(gcc, kGccUsb3PhyGdsc + 4u) & kGdscPowerUpComplete) != 0) &&
                    ((MmRd32(gcc, kGccUsb3PhyAux) & kCbcrClkOff) == 0) &&
                    ((MmRd32(gcc, kGccUsb3PhyComAux) & kCbcrClkOff) == 0);

    if (!phyWasUp) {
        MmWr32(gcc, kGccUsb3PhyGdsc, (gdscVal & ~(kGdscHwControl | kGdscSwOverride | kGdscSwCollapse)) | kGdscRetainFf);
        bool gdscOk = false;
        for (int i = 0; i < 1500; ++i) {
            if (MmRd32(gcc, kGccUsb3PhyGdsc + 4u) & kGdscPowerUpComplete) { gdscOk = true; break; }
            delayUs(1);
        }
        if (!gdscOk) return false;
        /* 仅当 PHY 尚未上电时执行冷复位，绝不复位运行中的 USB 3 扩展坞 */
        for (unsigned asserted = 2; asserted--;) {
            MmWr32(gcc, kGccPhyBcr, (MmRd32(gcc, kGccPhyBcr) & ~1u) | asserted);
            (void)MmRd32(gcc, kGccPhyBcr);
            delayUs(1);
            MmWr32(gcc, kGccPhyCommonBcr, (MmRd32(gcc, kGccPhyCommonBcr) & ~1u) | asserted);
            (void)MmRd32(gcc, kGccPhyCommonBcr);
            delayUs(1);
        }
        if (!clkOn(kGccUsb3PhyAux) || !clkOn(kGccUsb3PhyComAux)) return false;
        MmWr32(gcc, kGccPhyPipeSource, MmRd32(gcc, kGccPhyPipeSource) & ~3u);
        MmWr32(gcc, kGccUsb3PhyPipe, MmRd32(gcc, kGccUsb3PhyPipe) | kCbcrClkEnable);
    } else {
        if (!clkOn(kGccUsb3PhyAux) || !clkOn(kGccUsb3PhyComAux)) return false;
    }

    uint32_t curMode = MmRd32(qmp, kComMode);
    bool usb3Live = !four && phyWasUp && ((curMode & kModeUsb3) != 0);

    if (usb3Live) {
        /* 2-lane DP 与运行中的 USB 3 扩展坞共享 PHY：绝不复位 USB3 半区，只启用 DP 半区并释放 DP 复位 */
        MmWr32(qmp, kComPowerDown, MmRd32(qmp, kComPowerDown) | 1u);
        MmWr32(qmp, kComTypec, 2u | (reverse ? 1u : 0u));
        MmWr32(qmp, kComMode, kModeDp | kModeUsb3);
        MmWr32(qmp, kComResetOverride, MmRd32(qmp, kComResetOverride) & ~kResetsDp);
        MmWr32(qmp, kComSwi, MmRd32(qmp, kComSwi) & ~3u);
        MmWr32(qmp, kComSwReset, MmRd32(qmp, kComSwReset) & ~1u);
    } else {
        /* 完整 ComboPhy::common 初始化序列（4-lane 纯 DP 或冷启动） */
        MmWr32(qmp, kComPowerDown, MmRd32(qmp, kComPowerDown) | 1u);
        MmWr32(qmp, kComResetOverride, MmRd32(qmp, kComResetOverride) | kResetsAll);
        MmWr32(qmp, kComTypec, 2u | (reverse ? 1u : 0u));
        MmWr32(qmp, kComMode, four ? kModeDp : (kModeDp | kModeUsb3));
        MmWr32(qmp, kComResetOverride, MmRd32(qmp, kComResetOverride) & ~(four ? kResetsDp : (kResetsDp | kResetsUsb3)));
        MmWr32(qmp, kComSwi, MmRd32(qmp, kComSwi) & ~3u);
        MmWr32(qmp, kComSwReset, MmRd32(qmp, kComSwReset) & ~1u);
        MmWr32(qmp, kPcsPowerDown, MmRd32(qmp, kPcsPowerDown) | 1u);
    }
    phyOwned = true;
    return true;
}

bool WinDpHost::scanout(Sm8750DpuOutputOp op, const Sm8750DpuTiming *timing) {
    if (!ctx || !ctx->adapter) return false;
    if (op == kSm8750DpuOutputStart && timing) {
        A830_DP_MODE m = {};
        m.Width = timing->width; m.Hfp = timing->hfp; m.Hsync = timing->hsync; m.Hbp = timing->hbp;
        m.Height = timing->height; m.Vfp = timing->vfp; m.Vsync = timing->vsync; m.Vbp = timing->vbp;
        m.PixelKhz = timing->pixelKhz;
        m.HsyncLow = timing->hsyncLow ? TRUE : FALSE;
        m.VsyncLow = timing->vsyncLow ? TRUE : FALSE;
        return NT_SUCCESS(A830DpuExtStart(ctx->adapter, &m));
    }
    if (op == kSm8750DpuOutputStop || op == kSm8750DpuOutputRelease) {
        A830DpuExtStop(ctx->adapter);
        return true;
    }
    return true;
}

void WinDpHost::plugged(const Sm8750DpDisplay &d) {
    if (!ctx) return;
    A830_DP_SNAPSHOT s = {};
    s.Connected = TRUE;
    s.Streaming = TRUE;
    s.Audio = d.audio ? TRUE : FALSE;
    s.ModeCount = (d.count > A830_DP_MAX_MODES) ? A830_DP_MAX_MODES : d.count;
    s.CurrentMode = (d.current < s.ModeCount) ? d.current : 0u;
    s.WidthMm = d.widthMm;
    s.HeightMm = d.heightMm;
    RtlCopyMemory(s.Vendor, d.vendor, sizeof(d.vendor));
    RtlCopyMemory(s.Name, d.name, sizeof(d.name));
    for (ULONG i = 0; i < s.ModeCount; ++i) {
        const auto &m = d.modes[i];
        s.Modes[i].Width        = m.timing.width;
        s.Modes[i].Hfp          = m.timing.hfp;
        s.Modes[i].Hsync        = m.timing.hsync;
        s.Modes[i].Hbp          = m.timing.hbp;
        s.Modes[i].Height       = m.timing.height;
        s.Modes[i].Vfp          = m.timing.vfp;
        s.Modes[i].Vsync        = m.timing.vsync;
        s.Modes[i].Vbp          = m.timing.vbp;
        s.Modes[i].PixelKhz     = m.timing.pixelKhz;
        s.Modes[i].Refresh16_16 = m.refresh;
        s.Modes[i].HsyncLow     = m.timing.hsyncLow ? TRUE : FALSE;
        s.Modes[i].VsyncLow     = m.timing.vsyncLow ? TRUE : FALSE;
    }
    const uint8_t *raw = ctx->output.rawEdid();
    const size_t rawLen = ctx->output.rawEdidLength();
    if (raw && rawLen >= 128u && rawLen <= sizeof(s.RawEdid)) {
        RtlCopyMemory(s.RawEdid, raw, rawLen);
        s.RawEdidLength = (ULONG)rawLen;
    } else {
        SynthesizeEdidFromDisplay(d, s.RawEdid);
        s.RawEdidLength = 128u;
    }

    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    ctx->snap = s;
    KeReleaseSpinLock(&ctx->lock, irql);

    A830MiniportIndicateDpPlug(ctx->adapter, TRUE);
}

void WinDpHost::unplugged() {
    if (!ctx) return;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    RtlZeroMemory(&ctx->snap, sizeof(ctx->snap));
    KeReleaseSpinLock(&ctx->lock, irql);

    A830MiniportIndicateDpPlug(ctx->adapter, FALSE);
}

static const char *DpStatusName(DpHotplugStatus st) {
    switch (st) {
    case DpHotplugStatus::Disconnected:    return "Disconnected";
    case DpHotplugStatus::Active:          return "Active";
    case DpHotplugStatus::InvalidPinLanes: return "InvalidPinLanes";
    case DpHotplugStatus::EdidAuxError:    return "EdidAuxError";
    case DpHotplugStatus::BadEdid:         return "BadEdid";
    case DpHotplugStatus::TrainFailed:     return "TrainFailed";
    case DpHotplugStatus::NoMode:          return "NoMode";
    case DpHotplugStatus::StreamFailed:    return "StreamFailed";
    case DpHotplugStatus::NoSink:          return "NoSink";
    default:                               return "Unknown";
    }
}

static void WriteDpDiag(WinDpContext *ctx) {
    if (!ctx || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    ERHAI_USBC_DP_STATE u;
    A830_DP_SNAPSHOT sn;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    u = ctx->usbc;
    const bool active = ctx->clientActive, awake = ctx->systemAwake;
    sn = ctx->snap;
    KeReleaseSpinLock(&ctx->lock, irql);

    const DpLink lk = ctx->output.link();
    const char *stStr = DpStatusName(ctx->output.status());
    const char *failStr = ctx->output.source().failure ? ctx->output.source().failure : "-";
    ULONG curW = 0, curH = 0, curHz = 0;
    if (sn.Connected && sn.ModeCount > 0) {
        const auto &m = sn.Modes[sn.CurrentMode < sn.ModeCount ? sn.CurrentMode : 0];
        curW = m.Width; curH = m.Height; curHz = (m.Refresh16_16 + 32768u) >> 16;
    }

    ULONG v[64] = {};
    ULONGLONG q[14] = {};
    A830ExtSample(ctx->adapter,awake && active && u.Hpd && ctx->host.railHeld &&
        ctx->host.hold() && sn.Streaming && ctx->output.status()==DpHotplugStatus::Active,q);
    A830R5Route(ctx->adapter,v); A830R5Copy(v+8);
    const ULONG latches=A830R4Latches();
    WCHAR buf[1536];
    RtlStringCchPrintfW(buf, RTL_NUMBER_OF(buf),
        L"en=%u lanes=%u ori=%u hpd=%u mux=%u pin=%u auxSw=%u plugs=%u irqs=%u | st=%S conn=%u modes=%u cur=%ux%u@%uHz link=%ukHzx%u aux=%u/%u(0x%X/0x%X) fail=%S name=%S R15 active=%u awake=%u dpu=%u rail=%u check=%u latch=%u path=%u src=%u seen=%u,%u early=%u invalid=%u queue=%u err=%u take=%u nomap=%u copied=%u starts=%u run=%u vs=%u type=%u addr1=%u mpo1=%u blank=%u badctx=%u vis=%u ack=%u pid=%u std1=%u bo=%u primary=%u stage=%u boFail=%u last=%X peakUs=%u slow=%u caps1=%u query=%u,%u null1=%u yes1=%u noAlloc1=%u noPost1=%u noRot1=%u noSize1=%u rect1=%ux%u:%ux%u pair=%u pairOk=%u modeOk=%u orphan=%u stale=%u pitch1=%u new1=%u sys1=%u open1=%u esc1=%u imp1=%u desc1=%u check1=%u drop1=%u hz1=%u/%u fallback1=%u unknown1=%u wrong0=%u fmt1=%u size0=%u blt1=%u",
        ctx->enabled ? 1u : 0u, (unsigned)u.Lanes, (unsigned)u.Orientation, (unsigned)u.Hpd,
        (unsigned)u.Mux, (unsigned)u.Pin, (unsigned)u.AuxRouted, u.Plugs, u.Irqs,
        stStr, sn.Connected ? 1u : 0u, sn.ModeCount, curW, curH, curHz,
        lk.rateKhz, lk.lanes, ctx->output.source().auxTransfers, ctx->output.source().auxErrors,
        ctx->output.source().auxFault.address, ctx->output.source().auxFault.interrupts,
        failStr, sn.Name[0] ? sn.Name : "-", active ? 1u : 0u, awake ? 1u : 0u,
        ctx->host.hold() ? 1u : 0u, ctx->host.railHeld ? 1u : 0u, A830R4Check(), latches,
        v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8],v[9],v[10],v[11],A830DpuExtIsRunning(ctx->adapter)?1u:0u,
        v[12],v[13],v[14],v[15],v[16],v[17],v[18],v[19],v[20],v[21],v[22],v[23],v[24],v[25],v[26],v[27],v[28],
        v[29],v[30],v[31],v[32],v[33],v[34],v[35],v[36],v[37],v[38],v[39],v[40],v[41],v[42],v[43],v[44],v[45],v[46],v[47],
        v[48],v[49],v[50],v[51],v[52],v[53],v[54],v[55],v[56],v[57],v[58],v[59],v[60],v[61],v[62],v[63]);

    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\qcom_gpu");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE hKey = nullptr;
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &oa))) {
        UNICODE_STRING name = RTL_CONSTANT_STRING(L"ErhaiDpDiag");
        size_t chars = 0;
        if (NT_SUCCESS(RtlStringCchLengthW(buf, RTL_NUMBER_OF(buf), &chars))) {
            ZwSetValueKey(hKey, &name, 0, REG_SZ, buf, (ULONG)((chars + 1) * sizeof(WCHAR)));
        }
        // Reuse the existing stack buffer. This is a DP worker snapshot,
        // never a per-frame registry write or a hotplug callback.
        const auto *sink=ctx->output.diagnosticSink();
        const auto &m=sn.Modes[sn.CurrentMode<sn.ModeCount?sn.CurrentMode:0];
        RtlStringCchPrintfW(buf,RTL_NUMBER_OF(buf),
            L"ok=%u gen=%u t100=%I64u hw=%u line=%u vs=%u submit=%u latch=%u replace=%u direct=%u bulk=%u cached=%u over=%u ops=%u peakCopyUs=%u skip=%u copy100=%I64u wait100=%I64u periodQ12=%u pixelK=%u total=%ux%u sink=%ukHzx%u attempts=%u budgetK=%u limitK=%u permille=%u edid=",
            q[0]?1u:0u,v[11],q[0],(ULONG)q[1],(ULONG)q[2],v[12],v[3],latches,
            (ULONG)q[3],(ULONG)q[4],(ULONG)q[5],(ULONG)q[6],(ULONG)q[7],(ULONG)q[8],(ULONG)q[9],
            (ULONG)q[10],q[11],q[12],(ULONG)q[13],m.PixelKhz,m.Width+m.Hfp+m.Hsync+m.Hbp,
            m.Height+m.Vfp+m.Vsync+m.Vbp,sink?sink->receiver().maxRateKhz:0u,
            sink?sink->receiver().maxLanes:0u,sink?sink->attempts():0u,lk.rateKhz*lk.lanes/3u,
            lk.rateKhz*lk.lanes/3u<kDpMaxPixelKhz?lk.rateKhz*lk.lanes/3u:kDpMaxPixelKhz,
            lk.rateKhz && lk.lanes?(ULONG)(3000ULL*m.PixelKhz/(lk.rateKhz*lk.lanes)):0u);
        if(sink) {
            const auto &ed=sink->edid();
            for(size_t i=0;i<ed.candidateCount();i++) {
                const auto mode=ed.candidate(i);
                const auto &t=mode.timing;
                if(!NT_SUCCESS(RtlStringCchLengthW(buf,RTL_NUMBER_OF(buf),&chars)))break;
                if(chars+64>=RTL_NUMBER_OF(buf)) {
                    if(chars+5<RTL_NUMBER_OF(buf))RtlStringCchPrintfW(buf+chars,RTL_NUMBER_OF(buf)-chars,L"...");
                    break;
                }
                bool listed=false;
                for(ULONG j=0;j<sn.ModeCount;j++) {
                    const auto &b=sn.Modes[j];
                    if(b.Width==t.hActive && b.Height==t.vActive && b.PixelKhz==t.pixelKhz &&
                       b.Hfp+b.Hbp+b.Hsync==t.hBlank && b.Vfp+b.Vbp+b.Vsync==t.vBlank)listed=true;
                }
                ULONG total=(t.hActive+(ULONG)t.hBlank)*(t.vActive+(ULONG)t.vBlank);
                ULONG hz=total?(ULONG)((1000ULL*t.pixelKhz+total/2)/total):0u;
                RtlStringCchPrintfW(buf+chars,RTL_NUMBER_OF(buf)-chars,L"%ux%u@%u:%u:%s,",
                    (ULONG)t.hActive,(ULONG)t.vActive,hz,t.pixelKhz,!mode.rgb?L"nonRGB":
                    !validDpTiming(t) || t.interlaced || !t.separateSync?L"timing":
                    t.hActive<640 || t.hActive>3840 || t.vActive<400 || t.vActive>2400?L"size":
                    t.pixelKhz>kDpMaxPixelKhz?L"clock":!edidModeFits(t,lk)?L"bandwidth":listed?L"listed":L"filtered");
            }
        }
        UNICODE_STRING refresh=RTL_CONSTANT_STRING(L"ErhaiDpRefresh");
        if(NT_SUCCESS(RtlStringCchLengthW(buf,RTL_NUMBER_OF(buf),&chars)))
            ZwSetValueKey(hKey,&refresh,0,REG_SZ,buf,(ULONG)((chars+1)*sizeof(WCHAR)));
        ZwClose(hKey);
    }
}

static VOID UsbcDpCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    auto *ctx = (WinDpContext *)CallbackContext;
    UNREFERENCED_PARAMETER(Argument2);
    if (!ctx || !Argument1) return;
    const auto *st = (const ERHAI_USBC_DP_STATE *)Argument1;
    if (st->Version != 1u) return;

    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    ctx->usbc = *st;
    KeReleaseSpinLock(&ctx->lock, irql);

    InterlockedIncrement(&ctx->seq);
    KeSetEvent(&ctx->wakeEvent, IO_NO_INCREMENT, FALSE);
}

static VOID DpWorkerThread(PVOID startContext) {
    auto *ctx = (WinDpContext *)startContext;
    WriteDpDiag(ctx);

    while (!InterlockedCompareExchange(&ctx->stopping, 0, 0)) {
        LONG curSeq = InterlockedCompareExchange(&ctx->seq, 0, 0);
        InterlockedExchange(&ctx->lastSeenSeq, curSeq);

        DpDemand d = {};
        KIRQL irql;
        KeAcquireSpinLock(&ctx->lock, &irql);
        d.port.lanes       = ctx->usbc.Lanes;
        d.port.orientation = ctx->usbc.Orientation;
        d.port.hpd         = (ctx->usbc.Hpd != 0);
        d.port.awake       = ctx->systemAwake;
        d.port.plugs       = ctx->usbc.Plugs;
        d.port.irqs        = ctx->usbc.Irqs;
        // A primary-only VidPn is not an absent WDDM client. Allow discovery
        // on a new routed HPD; reconcile() resets 'on' only on a port change.
        const bool discover = !ctx->output.test && !ctx->snap.Connected &&
            d.port.awake && d.port.hpd && ctx->usbc.Svid == 0xff01 &&
            (d.port.lanes == 2 || d.port.lanes == 4) && d.port.orientation <= 1 &&
            ctx->usbc.AuxRouted == d.port.orientation + 1u;
        d.client           = ctx->enabled && (ctx->clientActive || discover);
        d.on               = ctx->clientActive;
        d.mode             = ctx->desiredMode;
        KeReleaseSpinLock(&ctx->lock, irql);

        if (ctx->enabled) {
            ctx->output.reconcile(d);
        }
        WriteDpDiag(ctx);

        if (InterlockedCompareExchange(&ctx->seq, 0, 0) != curSeq) continue;
        LARGE_INTEGER timeout;
        timeout.QuadPart = d.on && d.port.hpd ? -10000000LL : -50000000LL; /* 1s active / 5s idle */
        KeWaitForSingleObject(&ctx->wakeEvent, Executive, KernelMode, FALSE, &timeout);
    }

    /* 退出前干净收尾释放硬件 */
    DpDemand off = {};
    off.client = false;
    off.on = false;
    off.port.hpd = false;
    off.port.awake = false;
    ctx->output.reconcile(off);
    ctx->host.unmapAll();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static WinDpContext *gDp = nullptr;

}  // namespace

extern "C" {

NTSTATUS A830DpStart(PVOID adapter) {
    if (gDp) return STATUS_SUCCESS;
    auto *ctx = (WinDpContext *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WinDpContext), 'pD38');
    if (!ctx) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(ctx, sizeof(*ctx));
    new (ctx) WinDpContext(adapter);
    ctx->enabled = ReadDpEnableReg();
    ULONG testMode = ReadDpTestModeReg();
    if (testMode == 1u) ctx->output.test = &kTest1440p60;
    else if (testMode == 2u) ctx->output.test = &kTest2160p60;

    /* 启动时先读取 sia9177 已记录的当前 Type-C Alt Mode 态（防启动顺序竞态） */
    ERHAI_USBC_DP_STATE initSt = {};
    if (ReadInitialUsbcDpReg(&initSt)) {
        ctx->usbc = initSt;
        InterlockedIncrement(&ctx->seq);
    }

    UNICODE_STRING cbName = RTL_CONSTANT_STRING(L"\\Callback\\ErhaiUsbcDp");
    OBJECT_ATTRIBUTES cbOa;
    InitializeObjectAttributes(&cbOa, &cbName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, nullptr, nullptr);
    if (NT_SUCCESS(ExCreateCallback(&ctx->usbcCb, &cbOa, TRUE, TRUE)) && ctx->usbcCb) {
        ctx->usbcCbReg = ExRegisterCallback(ctx->usbcCb, UsbcDpCallback, ctx);
    }

    gDp = ctx;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS st = PsCreateSystemThread(&ctx->threadHandle, THREAD_ALL_ACCESS, &oa, nullptr, nullptr, DpWorkerThread, ctx);
    if (!NT_SUCCESS(st)) {
        A830DpStop(adapter);
        return st;
    }
    return STATUS_SUCCESS;
}

VOID A830DpStop(PVOID adapter) {
    UNREFERENCED_PARAMETER(adapter);
    WinDpContext *ctx = gDp;
    if (!ctx) return;
    gDp = nullptr;

    InterlockedExchange(&ctx->stopping, 1);
    InterlockedIncrement(&ctx->seq);
    KeSetEvent(&ctx->wakeEvent, IO_NO_INCREMENT, FALSE);

    if (ctx->usbcCbReg) { ExUnregisterCallback(ctx->usbcCbReg); ctx->usbcCbReg = nullptr; }
    if (ctx->usbcCb)    { ObDereferenceObject(ctx->usbcCb); ctx->usbcCb = nullptr; }

    if (ctx->threadHandle) {
        PVOID obj = nullptr;
        if (NT_SUCCESS(ObReferenceObjectByHandle(ctx->threadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, nullptr))) {
            LARGE_INTEGER to; to.QuadPart = -30000000LL;
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, &to);
            ObDereferenceObject(obj);
        }
        ZwClose(ctx->threadHandle);
        ctx->threadHandle = nullptr;
    }
    ExFreePoolWithTag(ctx, 'pD38');
}

BOOLEAN A830DpIsConnected(PVOID adapter) {
    UNREFERENCED_PARAMETER(adapter);
    WinDpContext *ctx = gDp;
    if (!ctx || !ctx->enabled) return FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    BOOLEAN c = ctx->snap.Connected;
    KeReleaseSpinLock(&ctx->lock, irql);
    return c;
}

BOOLEAN A830DpGetSnapshot(PVOID adapter, A830_DP_SNAPSHOT *out) {
    UNREFERENCED_PARAMETER(adapter);
    WinDpContext *ctx = gDp;
    if (!ctx || !out || !ctx->enabled) return FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    *out = ctx->snap;
    KeReleaseSpinLock(&ctx->lock, irql);
    return out->Connected;
}

ULONG A830DpCopyEdid(PVOID adapter, ULONG offset, PVOID dst, ULONG maxLen) {
    A830_DP_SNAPSHOT sn;
    if (!A830DpGetSnapshot(adapter, &sn) || !dst || !maxLen || offset >= sn.RawEdidLength) return 0u;
    ULONG n = sn.RawEdidLength - offset;
    if (n > maxLen) n = maxLen;
    RtlCopyMemory(dst, sn.RawEdid + offset, n);
    return n;
}

VOID A830DpSetActive(PVOID adapter, BOOLEAN active) {
    UNREFERENCED_PARAMETER(adapter);
    WinDpContext *ctx = gDp;
    if (!ctx) return;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    bool changed = (ctx->clientActive != (active != FALSE));
    ctx->clientActive = (active != FALSE);
    KeReleaseSpinLock(&ctx->lock, irql);
    if (changed) {
        InterlockedIncrement(&ctx->seq);
        KeSetEvent(&ctx->wakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

BOOLEAN A830DpSelectMode(PVOID adapter, const A830_DP_MODE *mode) {
    WinDpContext *ctx = gDp;
    if (!ctx || ctx->adapter!=adapter || !mode) return FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    bool found = false;
    Sm8750DpuTiming chosen = {};
    for (ULONG i = 0; ctx->snap.Connected && i < ctx->snap.ModeCount; ++i) {
        const auto &m = ctx->snap.Modes[i];
        if (m.Width==mode->Width && m.Height==mode->Height && m.PixelKhz==mode->PixelKhz &&
            m.Hfp==mode->Hfp && m.Hsync==mode->Hsync && m.Hbp==mode->Hbp &&
            m.Vfp==mode->Vfp && m.Vsync==mode->Vsync && m.Vbp==mode->Vbp &&
            m.HsyncLow==mode->HsyncLow && m.VsyncLow==mode->VsyncLow) {
            chosen.width = m.Width; chosen.hfp = m.Hfp; chosen.hsync = m.Hsync; chosen.hbp = m.Hbp;
            chosen.height = m.Height; chosen.vfp = m.Vfp; chosen.vsync = m.Vsync; chosen.vbp = m.Vbp;
            chosen.pixelKhz = m.PixelKhz;
            chosen.hsyncLow = m.HsyncLow != FALSE;
            chosen.vsyncLow = m.VsyncLow != FALSE;
            found = true;
            break;
        }
    }
    bool changed = found && !(ctx->desiredMode == chosen);
    if (changed) ctx->desiredMode = chosen;
    KeReleaseSpinLock(&ctx->lock, irql);
    if (changed) {
        InterlockedIncrement(&ctx->seq);
        KeSetEvent(&ctx->wakeEvent, IO_NO_INCREMENT, FALSE);
    }
    return found ? TRUE : FALSE;
}

VOID A830DpSetSystemAwake(PVOID adapter, BOOLEAN awake) {
    UNREFERENCED_PARAMETER(adapter);
    WinDpContext *ctx = gDp;
    if (!ctx) return;
    KIRQL irql;
    KeAcquireSpinLock(&ctx->lock, &irql);
    bool changed = (ctx->systemAwake != (awake != FALSE));
    ctx->systemAwake = (awake != FALSE);
    KeReleaseSpinLock(&ctx->lock, irql);
    if (changed) {
        InterlockedIncrement(&ctx->seq);
        KeSetEvent(&ctx->wakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

}  // extern "C"
