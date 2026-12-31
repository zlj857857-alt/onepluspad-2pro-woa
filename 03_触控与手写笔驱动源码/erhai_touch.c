// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus Pad 2 Pro (erhai / SM8750) Native Novatek NT36536 Touch & Active Pen Driver for Windows 11 ARM64
// Features:
//  - 10-Finger Multi-Touch (3392x2400) + Native Windows Ink Active Stylus (OnePlus Pencil Pro & 6 pen modes)
//  - 16384-level Pressure, +/-60 deg X/Y Tilt, Hover, Barrel/Eraser side buttons, 0xF0 ID-frame anti-break
//  - Optimized SPI transfer (65B touch-only / 80B touch+pen, reduced DSB barrier overhead)
//  - Wake/Resume firmware liveness check & automatic master/slave cascade firmware reload

#include <ntddk.h>
#include <vhf.h>
#include "nt36536_fw.h"

#define ERHAI_TAG            'hcrE'
#define TLMM_BASE            0x0F100000ULL
#define TLMM_STRIDE          0x1000ULL

#define GPIO_MISO            48u
#define GPIO_MOSI            49u
#define GPIO_CLK             50u
#define GPIO_CS              51u
#define GPIO_IRQ             162u
#define GPIO_HALL_LID        97u

#define SENSOR_W             2400
#define SENSOR_H             3392
#define SCREEN_W             3392
#define SCREEN_H             2400
#define PEN_W                33920
#define PEN_H                24000
#define PEN_PRESSURE_MAX     16384
#define PEN_TILT_MAX         60
#define MAX_CONTACTS         10

#define REPORT_ID_TOUCH      1
#define REPORT_ID_MAXCOUNT   2
#define REPORT_ID_PEN        3

#define PEN_TYPE_OFF         0u
#define PEN_TYPE_DEFAULT     1u   /* 1 = 0x10 (NVT_EXT_PEN_SCAN_ON / OPPO Pencil 2 & OnePlus Stylo 2 默认协议) */
#define PEN_TYPE_MAX         6u
#define PALM_REJECT_MS       120ULL
#define PEN_GONE_MS          100ULL /* 对齐上游 v0.16.0 StylusHid.h kPenGoneMs：丢抬笔帧时 100ms 自动释放防粘笔 */

#define PEN_FLAG_TIP         0x01u
#define PEN_FLAG_BARREL      0x02u
#define PEN_FLAG_ERASER      0x04u
#define PEN_FLAG_INVERT      0x08u
#define PEN_FLAG_INRANGE     0x10u

// Standard Windows 10/11 10-Finger Multi-Touch + Active Stylus Pen HID Report Descriptor
#define FINGER_COLLECTION \
    0x05, 0x0D,                         /* Usage Page (Digitizers) */ \
    0x09, 0x22,                         /* Usage (Finger) */ \
    0xA1, 0x02,                         /* Collection (Logical) */ \
        0x09, 0x42,                     /*   Usage (Tip Switch) */ \
        0x09, 0x32,                     /*   Usage (In Range) */ \
        0x15, 0x00,                     /*   Logical Minimum (0) */ \
        0x25, 0x01,                     /*   Logical Maximum (1) */ \
        0x75, 0x01,                     /*   Report Size (1) */ \
        0x95, 0x02,                     /*   Report Count (2) */ \
        0x81, 0x02,                     /*   Input (Data,Var,Abs) */ \
        0x95, 0x06,                     /*   Report Count (6) - padding */ \
        0x81, 0x03,                     /*   Input (Const,Var,Abs) */ \
        0x75, 0x08,                     /*   Report Size (8) */ \
        0x09, 0x51,                     /*   Usage (Contact Identifier) */ \
        0x95, 0x01,                     /*   Report Count (1) */ \
        0x15, 0x00,                     /*   Logical Minimum (0) */ \
        0x26, 0xFF, 0x00,               /*   Logical Maximum (255) */ \
        0x81, 0x02,                     /*   Input (Data,Var,Abs) */ \
        0x05, 0x01,                     /*   Usage Page (Generic Desktop) */ \
        0x75, 0x10,                     /*   Report Size (16) */ \
        0x55, 0x0E,                     /*   Unit Exponent (-2) */ \
        0x65, 0x11,                     /*   Unit (cm) */ \
        0x09, 0x30,                     /*   Usage (X) */ \
        0x35, 0x00,                     /*   Physical Minimum (0) */ \
        0x46, 0xB4, 0x0A,               /*   Physical Maximum (2740 = 27.4 cm, 实测 274 mm) */ \
        0x26, 0x3F, 0x0D,               /*   Logical Maximum (3391 = 0x0D3F) */ \
        0x81, 0x02,                     /*   Input (Data,Var,Abs) */ \
        0x09, 0x31,                     /*   Usage (Y) */ \
        0x46, 0x8A, 0x07,               /*   Physical Maximum (1930 = 19.3 cm, 实测 193 mm) */ \
        0x26, 0x5F, 0x09,               /*   Logical Maximum (2399 = 0x095F) */ \
        0x81, 0x02,                     /*   Input (Data,Var,Abs) */ \
    0xC0                                /* End Collection */

static UCHAR g_HidReportDescriptor[] = {
    /* ===== Collection 1: 10-Finger Touch Screen ===== */
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x04,                         /* Usage (Touch Screen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, REPORT_ID_TOUCH,              /*   Report ID (1) */
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    0x05, 0x0D,                         /*   Usage Page (Digitizers) */
    0x09, 0x56,                         /*   Usage (Scan Time) */
    0x55, 0x0C,                         /*   Unit Exponent (-4) */
    0x66, 0x01, 0x10,                   /*   Unit (Seconds) */
    0x47, 0xFF, 0xFF, 0x00, 0x00,       /*   Physical Maximum (65535) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,       /*   Logical Maximum (65535) */
    0x75, 0x10,                         /*   Report Size (16) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) */
    0x09, 0x54,                         /*   Usage (Contact Count) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, MAX_CONTACTS,                 /*   Logical Maximum (10) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) */
    0x85, REPORT_ID_MAXCOUNT,           /*   Report ID (2) */
    0x09, 0x55,                         /*   Usage (Contact Count Maximum) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, MAX_CONTACTS,                 /*   Logical Maximum (10) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x01,                         /*   Report Count (1) */
    0xB1, 0x02,                         /*   Feature (Data,Var,Abs) */
    0xC0,                               /* End Collection (Touch Screen) */

    /* ===== Collection 2: Windows Ink Active Stylus Pen (16384 Pressure + +/-60 Tilt) ===== */
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x02,                         /* Usage (Pen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, REPORT_ID_PEN,                /*   Report ID (3) */
    0x09, 0x20,                         /*   Usage (Stylus) */
    0xA1, 0x00,                         /*   Collection (Physical) */
        0x09, 0x42,                     /*     Usage (Tip Switch) */
        0x09, 0x44,                     /*     Usage (Barrel Switch) */
        0x09, 0x45,                     /*     Usage (Eraser) */
        0x09, 0x3C,                     /*     Usage (Invert) */
        0x09, 0x32,                     /*     Usage (In Range) */
        0x15, 0x00,                     /*     Logical Minimum (0) */
        0x25, 0x01,                     /*     Logical Maximum (1) */
        0x75, 0x01,                     /*     Report Size (1) */
        0x95, 0x05,                     /*     Report Count (5) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
        0x95, 0x03,                     /*     Report Count (3) - padding */
        0x81, 0x03,                     /*     Input (Const,Var,Abs) */
        0x05, 0x01,                     /*     Usage Page (Generic Desktop) */
        0x75, 0x10,                     /*     Report Size (16) */
        0x95, 0x01,                     /*     Report Count (1) */
        0x55, 0x0E,                     /*     Unit Exponent (-2) */
        0x65, 0x11,                     /*     Unit (cm) */
        0x35, 0x00,                     /*     Physical Minimum (0) */
        0x09, 0x30,                     /*     Usage (X) */
        0x46, 0xB4, 0x0A,               /*     Physical Maximum (2740 = 27.4 cm, 实测 274 mm) */
        0x27, 0x7F, 0x84, 0x00, 0x00,   /*     Logical Maximum (33919 = 0x847F) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
        0x09, 0x31,                     /*     Usage (Y) */
        0x46, 0x8A, 0x07,               /*     Physical Maximum (1930 = 19.3 cm, 实测 193 mm) */
        0x26, 0xBF, 0x5D,               /*     Logical Maximum (23999 = 0x5DBF) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
        0x05, 0x0D,                     /*     Usage Page (Digitizers) */
        0x55, 0x00,                     /*     Unit Exponent (0) */
        0x65, 0x00,                     /*     Unit (None) */
        0x35, 0x00,                     /*     Physical Minimum (0) */
        0x09, 0x30,                     /*     Usage (Tip Pressure) */
        0x46, 0x00, 0x40,               /*     Physical Maximum (16384) */
        0x26, 0x00, 0x40,               /*     Logical Maximum (16384) */
        0x75, 0x10,                     /*     Report Size (16) */
        0x95, 0x01,                     /*     Report Count (1) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
        0x09, 0x3D,                     /*     Usage (X Tilt) */
        0x09, 0x3E,                     /*     Usage (Y Tilt) */
        0x65, 0x14,                     /*     Unit (English Rotation - Degrees) */
        0x55, 0x00,                     /*     Unit Exponent (0) */
        0x15, 0xC4,                     /*     Logical Minimum (-60) */
        0x25, 0x3C,                     /*     Logical Maximum (60) */
        0x35, 0xC4,                     /*     Physical Minimum (-60) */
        0x45, 0x3C,                     /*     Physical Maximum (60) */
        0x75, 0x08,                     /*     Report Size (8) */
        0x95, 0x02,                     /*     Report Count (2) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
        0x09, 0x56,                     /*     Usage (Scan Time) */
        0x55, 0x0C,                     /*     Unit Exponent (-4) */
        0x66, 0x01, 0x10,               /*     Unit (Seconds) */
        0x15, 0x00,                     /*     Logical Minimum (0) */
        0x35, 0x00,                     /*     Physical Minimum (0) */
        0x47, 0xFF, 0xFF, 0x00, 0x00,   /*     Physical Maximum (65535) */
        0x27, 0xFF, 0xFF, 0x00, 0x00,   /*     Logical Maximum (65535) */
        0x75, 0x10,                     /*     Report Size (16) */
        0x95, 0x01,                     /*     Report Count (1) */
        0x81, 0x02,                     /*     Input (Data,Var,Abs) */
    0xC0,                               /*   End Collection (Physical) */
    0xC0                                /* End Collection (Pen) */
};

#pragma pack(push, 1)
typedef struct _TOUCH_SLOT {
    UCHAR  Flags;     // bit0=TipSwitch, bit1=InRange
    UCHAR  ContactId;
    USHORT X;
    USHORT Y;
} TOUCH_SLOT;

typedef struct _TOUCH_INPUT_REPORT {
    UCHAR      ReportId;
    TOUCH_SLOT Slots[MAX_CONTACTS];
    USHORT     ScanTime;
    UCHAR      ContactCount;
} TOUCH_INPUT_REPORT;

typedef struct _PEN_INPUT_REPORT {
    UCHAR  ReportId;
    UCHAR  Flags;     // bit0=Tip, bit1=Barrel, bit2=Eraser, bit3=Invert, bit4=InRange
    USHORT X;
    USHORT Y;
    USHORT Pressure;
    SCHAR  TiltX;
    SCHAR  TiltY;
    USHORT ScanTime;
} PEN_INPUT_REPORT;
#pragma pack(pop)

_Static_assert(sizeof(TOUCH_INPUT_REPORT) == 64, "TOUCH_INPUT_REPORT size");
_Static_assert(sizeof(PEN_INPUT_REPORT) == 12, "PEN_INPUT_REPORT size");

typedef struct _GPIO_PIN {
    volatile ULONG *Regs;
    ULONG OrigCtl;
    ULONG OrigOut;
    ULONG OrigIntr;
} GPIO_PIN;

typedef struct _CONTACT_STATE {
    BOOLEAN Active;
    USHORT  X;
    USHORT  Y;
} CONTACT_STATE;

typedef struct _PEN_STATE {
    BOOLEAN Active;
    USHORT  X;
    USHORT  Y;
} PEN_STATE;

typedef struct _ERHAI_TOUCH_EXT {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;
    VHFHANDLE      VhfHandle;
    PCALLBACK_OBJECT BoostCb;
    PCALLBACK_OBJECT LidCb;
    PVOID          LidCbReg;
    PCALLBACK_OBJECT DisplayPwrCb;
    PVOID          DisplayPwrCbReg;
    PVOID          ThreadObj;
    volatile LONG  StopFlag;
    volatile LONG  Suspended;
    volatile LONG  DisplayOff;
    volatile LONG  WakeCheckPending;
    volatile LONG  LidClosedCb;
    BOOLEAN        Started;
    BOOLEAN        WideCoord;
    BOOLEAN        PalmRejection;
    BOOLEAN        LidClosed;
    BOOLEAN        HallArmed;
    UCHAR          BootFwVer;
    UCHAR          PenType;
    BOOLEAN        PenEnabled;
    ULONG          HalfCycleTicks;
    GPIO_PIN       Bus[4]; // 0=MISO, 1=MOSI, 2=CLK, 3=CS
    GPIO_PIN       Irq;
    GPIO_PIN       Hall;   // GPIO97 合盖霍尔只读兜底
    CONTACT_STATE  Prev[MAX_CONTACTS];
    PEN_STATE      PenPrev;
    ULONGLONG      PenLastActiveMs;
    ULONGLONG      LastInputMs;
    ULONGLONG      LastCfgPollMs;
    ULONGLONG      LastPenDiagMs;
    ULONG          IrqCount;
    ULONG          TouchFrames;
    ULONG          PenFrames;
    ULONG          PenReleases;
    ULONG          PenIdFrames;
    ULONG          PenBadChecksums;
    ULONG          PenLost;
    ULONG          LastReportedPenFrames;
    ULONG          LastReportedPenLost;
    ULONG          WakeReloads;
} ERHAI_TOUCH_EXT;

static __inline ULONGLONG ReadCntvct(void) {
    ULONGLONG v;
    __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

static __inline ULONGLONG ReadCntfrq(void) {
    ULONGLONG v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}

static __inline USHORT CurrentScanTime100us(void) {
    ULONGLONG ticks = ReadCntvct();
    ULONGLONG freq  = ReadCntfrq();
    if (freq == 0) freq = 19200000ULL;
    return (USHORT)((ticks * 10000ULL / freq) & 0xFFFFu);
}

static __inline int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static __inline void PauseTicks(ULONG ticks) {
    __asm__ volatile("dsb sy" ::: "memory");
    ULONGLONG start = ReadCntvct();
    while ((ReadCntvct() - start) < ticks) {
        __asm__ volatile("yield" ::: "memory");
    }
}

/* ARMv8 control-dependency + ISB barrier (DDI 0487 B2.3.4) anchored on Device-nGnRnE MISO load,
 * eliminating redundant DSB SY before MISO sampling while strictly bounding CLK high duration. */
static __inline void PauseTicksAfterLoad(ULONG ticks, ULONG depVal) {
    ULONGLONG start;
    __asm__ volatile(
        "cbnz %w1, 1f\n"
        "1:\n"
        "isb\n"
        "mrs %0, cntvct_el0\n"
        : "=r"(start)
        : "r"(depVal)
        : "memory");
    while ((ReadCntvct() - start) < ticks) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static void SleepMs(ULONG ms) {
    LARGE_INTEGER interval;
    interval.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static void WriteRegDword(PCWSTR name, ULONG value) {
    UNICODE_STRING keyPath, valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG disp = 0;

    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\erhai_touch\\Status");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp))) {
        RtlInitUnicodeString(&valName, name);
        ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &value, sizeof(value));
        ZwClose(hKey);
    }
}

static __inline ULONGLONG NowMs(void) {
    return KeQueryInterruptTime() / 10000ULL;
}

static UCHAR ReadConfiguredPenType(void) {
    ULONG val = PEN_TYPE_DEFAULT;
    ULONG defVal = PEN_TYPE_DEFAULT;
    RTL_QUERY_REGISTRY_TABLE q[2];
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    q[0].Name = L"PenType";
    q[0].EntryContext = &val;
    q[0].DefaultType = REG_DWORD;
    q[0].DefaultData = &defVal;
    q[0].DefaultLength = sizeof(defVal);
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"erhai_touch\\Parameters", q, NULL, NULL))) {
        if (val <= PEN_TYPE_MAX) return (UCHAR)val;
    }
    return PEN_TYPE_DEFAULT;
}

static BOOLEAN ReadConfiguredPalmRejection(void) {
    ULONG val = 1u;
    ULONG defVal = 1u;
    RTL_QUERY_REGISTRY_TABLE q[2];
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    q[0].Name = L"PalmRejection";
    q[0].EntryContext = &val;
    q[0].DefaultType = REG_DWORD;
    q[0].DefaultData = &defVal;
    q[0].DefaultLength = sizeof(defVal);
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"erhai_touch\\Parameters", q, NULL, NULL))) {
        return val != 0;
    }
    return TRUE;
}

/* 0=禁用 GPIO97 霍尔屏蔽; 1=智能自适配(开机见到高电平才武装,防误锁); 2=强制启用 */
static ULONG ReadConfiguredHallLidMode(void) {
    ULONG val = 1u;
    ULONG defVal = 1u;
    RTL_QUERY_REGISTRY_TABLE q[2];
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    q[0].Name = L"HallLidEnable";
    q[0].EntryContext = &val;
    q[0].DefaultType = REG_DWORD;
    q[0].DefaultData = &defVal;
    q[0].DefaultLength = sizeof(defVal);
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"erhai_touch\\Parameters", q, NULL, NULL))) {
        return (val <= 2u) ? val : 1u;
    }
    return 1u;
}

static VOID LidStateCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)CallbackContext;
    UNREFERENCED_PARAMETER(Argument2);
    if (!ext) return;
    InterlockedExchange(&ext->LidClosedCb, (Argument1 != NULL) ? 1L : 0L);
}

static VOID DisplayPowerCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)CallbackContext;
    UNREFERENCED_PARAMETER(Argument2);
    if (!ext) return;
    LONG off = (Argument1 == NULL) ? 1L : 0L;
    LONG prev = InterlockedExchange(&ext->DisplayOff, off);
    if (prev && !off) {
        InterlockedExchange(&ext->WakeCheckPending, 1L);
    }
}

/* ColorOS 17 OPD2413_11.F.33 NT36536 0x7f pen-scan sub-commands:
 * 0=0x11(off), 1=0x10(4857), 2=0x12(4D45), 3=0x13(OnePlus Pencil Pro),
 * 4=0x15(5357.01), 5=0x18(4D45.04), 6=0x19(4D45.05) */
static UCHAR PenScanSubcmd(UCHAR penType) {
    switch (penType) {
    case 0: return 0x11;
    case 1: return 0x10;
    case 2: return 0x12;
    case 3: return 0x13;
    case 4: return 0x15;
    case 5: return 0x18;
    case 6: return 0x19;
    default: return 0x13;
    }
}

static BOOLEAN PinOpen(GPIO_PIN *pin, ULONG gpio) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)(TLMM_BASE + (ULONGLONG)gpio * TLMM_STRIDE);
    pin->Regs = (volatile ULONG *)MmMapIoSpace(pa, (SIZE_T)TLMM_STRIDE, MmNonCached);
    if (!pin->Regs) return FALSE;
    pin->OrigCtl  = pin->Regs[0];
    pin->OrigOut  = pin->Regs[1] & 2u;
    pin->OrigIntr = pin->Regs[2];
    return TRUE;
}

static void PinClose(GPIO_PIN *pin, BOOLEAN restore) {
    if (!pin->Regs) return;
    if (restore) {
        pin->Regs[2] = pin->OrigIntr;
        pin->Regs[1] = pin->OrigOut;
        pin->Regs[0] = pin->OrigCtl;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    MmUnmapIoSpace((PVOID)pin->Regs, (SIZE_T)TLMM_STRIDE);
    pin->Regs = NULL;
}

static void PinConfigure(GPIO_PIN *pin, ULONG drive, BOOLEAN out) {
    ULONG ctl = (pin->OrigCtl & ~0x3FFu) | (drive << 6) | ((out ? 1u : 0u) << 9);
    if (pin->OrigCtl & (1u << 11)) ctl |= (1u << 12); // egpio_enable
    pin->Regs[0] = ctl;
}

static __inline void PinSet(GPIO_PIN *pin, BOOLEAN high) {
    pin->Regs[1] = high ? 2u : 0u;
    __asm__ volatile("dsb sy" ::: "memory");
}

static __inline void PinSetRaw(GPIO_PIN *pin, BOOLEAN high) {
    pin->Regs[1] = high ? 2u : 0u;
}

static __inline void SpiBegin(ERHAI_TOUCH_EXT *ext) {
    PinSet(&ext->Bus[3], FALSE); // CS low
    KeStallExecutionProcessor(2);
}

static __inline void SpiEnd(ERHAI_TOUCH_EXT *ext) {
    PauseTicks(ext->HalfCycleTicks);
    PinSet(&ext->Bus[3], TRUE); // CS high
    KeStallExecutionProcessor(2);
}

/* Pure-TX SPI Mode 0 byte: skips MISO reads and redundant MOSI writes when consecutive bits match.
 * Precondition: CS=0, CLK=0, MOSI matches *mosiHigh. Leaves CLK=0 without trailing low pace. */
static __inline void SpiWriteByte(ERHAI_TOUCH_EXT *ext, UCHAR tx, BOOLEAN *mosiHigh) {
    for (int i = 0; i < 8; i++) {
        BOOLEAN bit = (tx & 0x80u) != 0;
        if (bit != *mosiHigh) {
            PinSetRaw(&ext->Bus[1], bit);
            *mosiHigh = bit;
        }
        PauseTicks(ext->HalfCycleTicks);
        PinSetRaw(&ext->Bus[2], TRUE);
        PauseTicks(ext->HalfCycleTicks);
        PinSetRaw(&ext->Bus[2], FALSE);
        tx <<= 1;
    }
}

/* Pure-RX SPI Mode 0 byte: MOSI stays low across entire payload read.
 * Precondition: CS=0, CLK=0 held low >= half-cycle (first MISO bit settled), MOSI=0.
 * Leaves CLK=0 held low >= half-cycle so consecutive calls stream seamlessly. */
static __inline UCHAR SpiReadByte(ERHAI_TOUCH_EXT *ext) {
    UCHAR rx = 0;
    for (int i = 0; i < 8; i++) {
        PinSetRaw(&ext->Bus[2], TRUE);
        ULONG sample = ext->Bus[0].Regs[1];
        PauseTicksAfterLoad(ext->HalfCycleTicks, sample);
        rx = (UCHAR)((rx << 1) | (sample & 1u));
        PinSetRaw(&ext->Bus[2], FALSE);
        PauseTicks(ext->HalfCycleTicks);
    }
    return rx;
}

static void NvtSelectPage(ERHAI_TOUCH_EXT *ext, ULONG addr) {
    BOOLEAN mosiHigh = FALSE;
    PinSetRaw(&ext->Bus[1], FALSE);
    SpiBegin(ext);
    SpiWriteByte(ext, 0xFF, &mosiHigh);
    SpiWriteByte(ext, (UCHAR)((addr >> 15) & 0xFF), &mosiHigh);
    SpiWriteByte(ext, (UCHAR)((addr >> 7) & 0xFF), &mosiHigh);
    SpiEnd(ext);
}

static void NvtWrite(ERHAI_TOUCH_EXT *ext, ULONG addr, const UCHAR *data, ULONG size) {
    BOOLEAN mosiHigh = FALSE;
    NvtSelectPage(ext, addr);
    PinSetRaw(&ext->Bus[1], FALSE);
    SpiBegin(ext);
    SpiWriteByte(ext, (UCHAR)(0x80u | (addr & 0x7Fu)), &mosiHigh);
    for (ULONG i = 0; i < size; i++) SpiWriteByte(ext, data[i], &mosiHigh);
    SpiEnd(ext);
}

static void NvtWord(ERHAI_TOUCH_EXT *ext, ULONG addr, ULONG val, ULONG size) {
    UCHAR buf[4];
    for (ULONG i = 0; i < size; i++) buf[i] = (UCHAR)((val >> (8 * i)) & 0xFF);
    NvtWrite(ext, addr, buf, size);
}

static void NvtRead(ERHAI_TOUCH_EXT *ext, ULONG addr, UCHAR *data, ULONG size) {
    BOOLEAN mosiHigh = FALSE;
    NvtSelectPage(ext, addr);
    PinSetRaw(&ext->Bus[1], FALSE);
    SpiBegin(ext);
    SpiWriteByte(ext, (UCHAR)(addr & 0x7Fu), &mosiHigh);
    SpiWriteByte(ext, 0, &mosiHigh);
    /* Transition cleanly into pure-RX: ensure MOSI=0 and CLK low settled >= half-cycle */
    if (mosiHigh) {
        PinSetRaw(&ext->Bus[1], FALSE);
    }
    PauseTicks(ext->HalfCycleTicks);
    for (ULONG i = 0; i < size; i++) data[i] = SpiReadByte(ext);
    SpiEnd(ext);
}

static BOOLEAN NvtApplyPenMode(ERHAI_TOUCH_EXT *ext, UCHAR penType) {
    UCHAR sub = PenScanSubcmd(penType);
    UCHAR state = 0;
    for (ULONG i = 0; i < 5; i++) {
        if (state != 0x7F) {
            NvtWord(ext, 0x130950, (ULONG)0x7Fu | ((ULONG)sub << 8), 2);
        }
        SleepMs(20);
        NvtRead(ext, 0x130950, &state, 1);
        if (state == 0) {
            ext->PenEnabled = (penType != PEN_TYPE_OFF);
            WriteRegDword(L"PenType", penType);
            WriteRegDword(L"PenScanOk", 1);
            return TRUE;
        }
    }
    ext->PenEnabled = FALSE;
    WriteRegDword(L"PenScanOk", 0);
    WriteRegDword(L"PenType", penType);
    return FALSE;
}

static BOOLEAN NvtCheckFirmwareAlive(ERHAI_TOUCH_EXT *ext) {
    UCHAR resetState = 0;
    UCHAR fwPair[2] = { 0, 0 };
    NvtRead(ext, 0x130960, &resetState, 1);
    NvtRead(ext, 0x130978, fwPair, sizeof(fwPair));
    if (resetState < 0xA0 || resetState > 0xAF) return FALSE;
    if (((ULONG)fwPair[0] + (ULONG)fwPair[1]) != 255u) return FALSE;
    if (ext->BootFwVer != 0 && fwPair[0] != ext->BootFwVer) return FALSE;
    return TRUE;
}

static BOOLEAN NvtDownloadFirmware(ERHAI_TOUCH_EXT *ext) {
    static const UCHAR zeros[6] = { 0 };
    static const UCHAR expected[6] = { 0x15, 0x0E, 0x00, 0x23, 0x65, 0x03 };
    UCHAR id[6] = { 0 };
    UCHAR cascade = 0, state = 0xFF;
    UCHAR info[38] = { 0 };

    typedef struct { ULONG addr, offset, size, crc; } FW_PART;
    static const FW_PART parts[4] = {
        { 0x000000, 0x00250, 0x1FE44, 0xA6B863AEu },
        { 0x100000, 0x22000, 0x159F8, 0xDF14AD7Eu },
        { 0x1159F8, 0x00000, 0x00100, 0 },
        { 0x115AF8, 0x00100, 0x00100, 0 }
    };

    WriteRegDword(L"Stage", 10);
    SleepMs(100);
    NvtWord(ext, 0x1FB43E, 0x69, 1);
    SleepMs(5);

    NvtWrite(ext, 0x1FB104, zeros, 6);
    {
        BOOLEAN mosiHigh = FALSE;
        PinSetRaw(&ext->Bus[1], FALSE);
        SpiBegin(ext);
        SpiWriteByte(ext, 0x04, &mosiHigh);
        SpiWriteByte(ext, 0x00, &mosiHigh);
        if (mosiHigh) PinSetRaw(&ext->Bus[1], FALSE);
        PauseTicks(ext->HalfCycleTicks);
        for (int i = 0; i < 6; i++) id[i] = SpiReadByte(ext);
        SpiEnd(ext);
    }

    WriteRegDword(L"Trim01", ((ULONG)id[0] << 24) | ((ULONG)id[1] << 16) | ((ULONG)id[2] << 8) | id[3]);
    WriteRegDword(L"Trim45", ((ULONG)id[4] << 8) | id[5]);

    /* 解除单批次 Trim ID 硬编码拦截：仅在 SPI 读回全 0x00 或全 0xFF（总线未通）时拒绝，
       其余批次均放行并由后续芯片硬件 CRC (0x1FC825) 与固件启动握手 (0xA0..0xAF) 做真实校验 */
    BOOLEAN allZero = TRUE, allFF = TRUE;
    for (int i = 0; i < 6; i++) {
        if (id[i] != 0x00) allZero = FALSE;
        if (id[i] != 0xFF) allFF = FALSE;
    }
    BOOLEAN trimExact = (id[0] == expected[0] && id[1] == expected[1] &&
                         id[3] == expected[3] && id[4] == expected[4] && id[5] == expected[5]);
    WriteRegDword(L"TrimExact", trimExact ? 1u : 0u);
    if (allZero || allFF) {
        WriteRegDword(L"Stage", 0xE001);
        return FALSE;
    }

    NvtRead(ext, 0x1FB12C, &cascade, 1);
    WriteRegDword(L"CascadeVal", (ULONG)cascade);
    if (cascade & 1u) {
        WriteRegDword(L"Stage", 0xE002);
        return FALSE;
    }

    NvtWord(ext, 0x1FB43E, 0x69, 1);
    SleepMs(5);

    for (ULONG i = 0; i < 2; i++) {
        ULONG reg = 0x1FCC30 + 16 * i;
        NvtWord(ext, reg,     parts[i].addr,     3);
        NvtWord(ext, reg + 4, parts[i].size - 1, 3);
        NvtWord(ext, reg + 8, parts[i].crc,      4);
    }
    NvtWord(ext, 0x1FC825, 0x56, 1);

    WriteRegDword(L"Stage", 20);
    for (ULONG p = 0; p < 4; p++) {
        for (ULONG n = 0; n < parts[p].size; n += 1024) {
            ULONG chunk = parts[p].size - n;
            if (chunk > 1024) chunk = 1024;
            NvtWrite(ext, parts[p].addr + n, g_nt36536_fw + parts[p].offset + n, chunk);
        }
    }

    state = 0xFF;
    for (ULONG n = 0; n < 200 && state != 0; n++) {
        NvtRead(ext, 0x1FC825, &state, 1);
        if (state) SleepMs(1);
    }
    if (state != 0) {
        WriteRegDword(L"Stage", 0xE003);
        return FALSE;
    }

    NvtWord(ext, 0x130960, 0x00, 1);
    NvtWord(ext, 0x130950, 0xAE, 1);
    NvtWord(ext, 0x1FB50D, 0x01, 1);

    state = 0;
    for (ULONG n = 0; n < 15; n++) {
        SleepMs(10);
        NvtRead(ext, 0x130960, &state, 1);
        if (state >= 0xA0 && state <= 0xAF) break;
    }
    WriteRegDword(L"BootState", state);
    if (state < 0xA0 || state > 0xAF) {
        WriteRegDword(L"Stage", 0xE004);
        return FALSE;
    }

    NvtRead(ext, 0x130978, info, sizeof(info));
    if (((ULONG)info[0] + (ULONG)info[1]) != 255u) {
        WriteRegDword(L"Stage", 0xE005);
        return FALSE;
    }
    ext->BootFwVer = info[0];
    ext->WideCoord = (info[12] == 0xF1);
    WriteRegDword(L"FwVer", info[0]);
    WriteRegDword(L"WideCoord", ext->WideCoord ? 1u : 0u);
    SleepMs(35);

    /* 开启手写笔邮箱 (0x017b) 并配置目标笔型扫描模式 */
    NvtWord(ext, 0x130950, 0x017Bu, 2);
    state = 0xFF;
    for (ULONG n = 0; n < 10; n++) {
        SleepMs(10);
        NvtRead(ext, 0x130950, &state, 1);
        if (state == 0) break;
    }
    if (state == 0) {
        WriteRegDword(L"PenMailboxOk", 1);
        NvtApplyPenMode(ext, ext->PenType);
    } else {
        WriteRegDword(L"PenMailboxOk", 0);
        ext->PenEnabled = FALSE;
        WriteRegDword(L"PenScanOk", 0);
    }

    WriteRegDword(L"Stage", 100);
    return TRUE;
}

static void SubmitTouchFrame(ERHAI_TOUCH_EXT *ext, const CONTACT_STATE cur[MAX_CONTACTS]) {
    TOUCH_INPUT_REPORT rpt;
    HID_XFER_PACKET pkt;
    UCHAR outCount = 0;
    BOOLEAN anyChange = FALSE;

    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.ReportId = REPORT_ID_TOUCH;

    for (UCHAR i = 0; i < MAX_CONTACTS; i++) {
        if (cur[i].Active) {
            rpt.Slots[outCount].Flags     = 0x03; // TipSwitch=1, InRange=1
            rpt.Slots[outCount].ContactId = (UCHAR)(i + 1);
            rpt.Slots[outCount].X         = cur[i].X;
            rpt.Slots[outCount].Y         = cur[i].Y;
            outCount++;
            anyChange = TRUE;
        } else if (ext->Prev[i].Active) {
            // Finger lifted: emit release frame with Tip=0, InRange=0
            rpt.Slots[outCount].Flags     = 0x00;
            rpt.Slots[outCount].ContactId = (UCHAR)(i + 1);
            rpt.Slots[outCount].X         = ext->Prev[i].X;
            rpt.Slots[outCount].Y         = ext->Prev[i].Y;
            outCount++;
            anyChange = TRUE;
        }
    }

    if (!anyChange || !ext->VhfHandle) return;

    rpt.ContactCount    = outCount;
    rpt.ScanTime        = CurrentScanTime100us();
    pkt.reportBuffer    = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId        = REPORT_ID_TOUCH;
    VhfReadReportSubmit(ext->VhfHandle, &pkt);
    if (ext->BoostCb && outCount > 0) {
        ExNotifyCallback(ext->BoostCb, NULL, NULL);
    }

    RtlCopyMemory(ext->Prev, cur, sizeof(ext->Prev));
    ext->TouchFrames++;
    ext->LastInputMs = NowMs();
}

static void SubmitPenRelease(ERHAI_TOUCH_EXT *ext) {
    if (!ext->PenPrev.Active || !ext->VhfHandle) return;
    PEN_INPUT_REPORT rpt;
    HID_XFER_PACKET pkt;
    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.ReportId        = REPORT_ID_PEN;
    rpt.Flags           = 0;
    rpt.X               = ext->PenPrev.X;
    rpt.Y               = ext->PenPrev.Y;
    rpt.ScanTime        = CurrentScanTime100us();
    pkt.reportBuffer    = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId        = REPORT_ID_PEN;
    VhfReadReportSubmit(ext->VhfHandle, &pkt);
    if (ext->BoostCb) {
        ExNotifyCallback(ext->BoostCb, NULL, NULL);
    }
    ext->PenPrev.Active = FALSE;
    ext->PenReleases++;
}

static void ReleaseTouchOnly(ERHAI_TOUCH_EXT *ext) {
    CONTACT_STATE empty[MAX_CONTACTS];
    RtlZeroMemory(empty, sizeof(empty));
    SubmitTouchFrame(ext, empty);
}

static void ProcessPenBlock(ERHAI_TOUCH_EXT *ext, const UCHAR *p) {
    if (p[0] == 0xFF) {
        SubmitPenRelease(ext);
        return;
    }
    /* 仅格式 0x01 携带坐标压感；0xF0(Pen ID) 等控制帧静默忽略，彻底防止断笔 */
    if (p[0] == 0xF0) {
        ext->PenIdFrames++;
        return;
    }
    if (p[0] != 0x01) return;

    UCHAR sum = 0;
    for (int i = 0; i < 14; i++) sum = (UCHAR)(sum + p[i]);
    if (sum != 0) {
        ext->PenBadChecksums++;
        return;
    }

    int sx = ((int)p[1] << 8) | p[2];
    int sy = ((int)p[3] << 8) | p[4];
    int pressure = ClampInt(((int)p[5] << 8) | p[6], 0, PEN_PRESSURE_MAX);
    int rawTiltX = (int)(SCHAR)p[7];
    int rawTiltY = (int)(SCHAR)p[8];
    int dist = ((int)p[9] << 8) | p[10];
    UCHAR btns = p[11];

    UCHAR flags = 0;
    BOOLEAN inRange = (pressure > 0 || dist > 0);
    if (!inRange) {
        SubmitPenRelease(ext);
        return;
    }
    flags |= PEN_FLAG_INRANGE;
    if (btns & 1u) flags |= PEN_FLAG_BARREL;
    /* 遵循微软 Windows Ink HID 规范：橡皮擦生效时清除 Tip Switch，避免 Tip+Eraser 冲突 */
    if (btns & 2u) {
        flags |= PEN_FLAG_INVERT;
        if (pressure > 0) flags |= PEN_FLAG_ERASER;
    } else if (pressure > 0) {
        flags |= PEN_FLAG_TIP;
    }

    /* 传感器坐标 (24000 x 33920) 顺时针旋转至横屏 (33920 x 24000) */
    int lx = ClampInt(sy, 0, PEN_W - 1);
    int ly = (PEN_H - 1) - ClampInt(sx, 0, PEN_H - 1);
    int tiltX = ClampInt(rawTiltY, -PEN_TILT_MAX, PEN_TILT_MAX);
    int tiltY = ClampInt(-rawTiltX, -PEN_TILT_MAX, PEN_TILT_MAX);

    /* 笔在位时立即更新活跃时间并释放残留触点，实现硬件级掌托防误触 */
    ext->PenLastActiveMs = NowMs();
    if (ext->PalmRejection) {
        ReleaseTouchOnly(ext);
    }

    if (!ext->VhfHandle) return;
    PEN_INPUT_REPORT rpt;
    HID_XFER_PACKET pkt;
    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.ReportId        = REPORT_ID_PEN;
    rpt.Flags           = flags;
    rpt.X               = (USHORT)lx;
    rpt.Y               = (USHORT)ly;
    rpt.Pressure        = (USHORT)((flags & (PEN_FLAG_TIP | PEN_FLAG_ERASER)) ? pressure : 0);
    rpt.TiltX           = (SCHAR)tiltX;
    rpt.TiltY           = (SCHAR)tiltY;
    rpt.ScanTime        = CurrentScanTime100us();

    pkt.reportBuffer    = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId        = REPORT_ID_PEN;
    VhfReadReportSubmit(ext->VhfHandle, &pkt);
    if (ext->BoostCb) {
        ExNotifyCallback(ext->BoostCb, NULL, NULL);
    }

    ext->PenPrev.Active = TRUE;
    ext->PenPrev.X      = rpt.X;
    ext->PenPrev.Y      = rpt.Y;
    ext->PenFrames++;
    ext->LastInputMs    = NowMs();
}

static void ReleaseAllInputs(ERHAI_TOUCH_EXT *ext) {
    ReleaseTouchOnly(ext);
    SubmitPenRelease(ext);
}

static void ArmTouchIrq(ERHAI_TOUCH_EXT *ext) {
    ext->Irq.Regs[2] = (ext->Irq.OrigIntr & ~0x1Fu) | 0x1Au;
    ext->Irq.Regs[3] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void ProcessTouchIrq(ERHAI_TOUCH_EXT *ext) {
    UCHAR frame[120];
    CONTACT_STATE cur[MAX_CONTACTS];
    UCHAR sum = 0;
    BOOLEAN recovery = TRUE;
    /* 无笔模式仅读 65 字节；启用手写笔模式读满 120 字节（对齐 Linux NVT_REPORT_LEN=121 与 macOS Nt36536.cpp） */
    ULONG readLen = ext->PenEnabled ? 120u : 65u;

    NvtRead(ext, 0x130900, frame, readLen);
    for (int i = 0; i < 6; i++) {
        if (frame[i] != 0x77) { recovery = FALSE; break; }
    }
    if (recovery) {
        ReleaseAllInputs(ext);
        if (NvtDownloadFirmware(ext)) {
            ext->WakeReloads++;
            ArmTouchIrq(ext);
        }
        return;
    }

    /* 合盖期间静默丢弃全部触控与笔输入，防止保护套压屏误唤醒或阻断休眠 */
    if (ext->LidClosed) {
        ReleaseAllInputs(ext);
        return;
    }

    for (int i = 0; i < 65; i++) sum = (UCHAR)(sum + frame[i]);
    if (sum != 0) return;

    if (ext->PenEnabled) {
        ProcessPenBlock(ext, frame + 65);
    }

    /* 掌托防误触：笔在位或抬笔后 120ms 缓冲期内抑制手指触控 */
    if (ext->PalmRejection && (ext->PenPrev.Active ||
        (ext->PenLastActiveMs && (NowMs() - ext->PenLastActiveMs) < PALM_REJECT_MS))) {
        ReleaseTouchOnly(ext);
        return;
    }

    RtlZeroMemory(cur, sizeof(cur));
    for (int slot = 0; slot < MAX_CONTACTS; slot++) {
        const UCHAR *p = frame + 6 * slot;
        ULONG id     = p[0] >> 3;
        ULONG status = p[0] & 7u;
        if (id == 0 || id > MAX_CONTACTS || (status != 1 && status != 2)) continue;
        int sx = ext->WideCoord ? (((int)p[1] << 8) | p[2]) / 10 : (((int)p[1] << 4) | (p[3] >> 4));
        int sy = ext->WideCoord ? (((int)p[3] << 8) | p[4]) / 10 : (((int)p[2] << 4) | (p[3] & 0x0F));
        if (sx < 0 || sx >= SENSOR_W || sy < 0 || sy >= SENSOR_H) continue;

        int lx = ClampInt(sy, 0, SCREEN_W - 1);
        int ly = ClampInt((SENSOR_W - 1) - sx, 0, SCREEN_H - 1);

        cur[id - 1].Active = TRUE;
        cur[id - 1].X = (USHORT)lx;
        cur[id - 1].Y = (USHORT)ly;
    }
    SubmitTouchFrame(ext, cur);
}

static void TouchWorkerThread(PVOID ctx) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)ctx;
    ULONGLONG freq = ReadCntfrq();
    if (freq == 0) freq = 19200000ULL;
    // ~90ns half cycle (~5.5MHz bit-bang SPI, well within NT36536 12MHz spec)
    ext->HalfCycleTicks = (ULONG)((freq * 90ULL + 999999999ULL) / 1000000000ULL);
    if (ext->HalfCycleTicks < 2) ext->HalfCycleTicks = 2;

    ext->PenType = ReadConfiguredPenType();
    ext->PalmRejection = ReadConfiguredPalmRejection();
    WriteRegDword(L"Stage", 1);
    WriteRegDword(L"PalmRejection", ext->PalmRejection ? 1u : 0u);

    BOOLEAN ok = PinOpen(&ext->Irq, GPIO_IRQ);
    for (ULONG i = 0; ok && i < 4; i++) {
        ok = PinOpen(&ext->Bus[i], GPIO_MISO + i);
    }
    (VOID)PinOpen(&ext->Hall, GPIO_HALL_LID); /* 只读不改配置，兜底合盖霍尔 */
    if (!ok) {
        WriteRegDword(L"Stage", 0xE000);
        goto cleanup;
    }
    WriteRegDword(L"OrigCtl48",  ext->Bus[0].OrigCtl);
    WriteRegDword(L"OrigCtl162", ext->Irq.OrigCtl);

    for (ULONG i = 0; i < 4; i++) {
        PinConfigure(&ext->Bus[i], (i % 2) ? 1u : 2u, FALSE);
        ext->Bus[i].Regs[2] = ext->Bus[i].OrigIntr & ~0x81u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    PinSet(&ext->Bus[3], TRUE);  // CS high
    PinSet(&ext->Bus[2], FALSE); // CLK low
    PinSet(&ext->Bus[1], FALSE); // MOSI low
    PinConfigure(&ext->Bus[3], 1u, TRUE);
    PinConfigure(&ext->Bus[2], 2u, TRUE);
    PinConfigure(&ext->Bus[1], 1u, TRUE);
    PinConfigure(&ext->Irq,    3u, FALSE);
    __asm__ volatile("dsb sy" ::: "memory");

    BOOLEAN fwOk = FALSE;
    for (ULONG attempt = 0; attempt < 3 && !fwOk; attempt++) {
        if (attempt > 0) SleepMs(300 * attempt);
        fwOk = NvtDownloadFirmware(ext);
    }
    if (!fwOk) {
        goto cleanup;
    }

    ArmTouchIrq(ext);

    ULONG hallMode = ReadConfiguredHallLidMode();
    BOOLEAN hallHighInit = (ext->Hall.Regs && ((ext->Hall.Regs[1] & 1u) != 0));
    ext->HallArmed = (hallMode == 2u) || (hallMode == 1u && hallHighInit);
    ext->LidClosed = ext->HallArmed && ext->Hall.Regs && !hallHighInit;
    WriteRegDword(L"HallInit",  hallHighInit ? 1u : 0u);
    WriteRegDword(L"LidClosed", ext->LidClosed ? 1u : 0u);
    WriteRegDword(L"HallArmed", ext->HallArmed ? 1u : 0u);

    BOOLEAN wasSuspended = FALSE;
    ULONG emptyIrqStreak = 0;
    ext->LastCfgPollMs = NowMs();
    ext->LastInputMs = ext->LastCfgPollMs;
    WriteRegDword(L"DisplayOff", 0);
    while (!InterlockedCompareExchange(&ext->StopFlag, 0, 0)) {
        BOOLEAN dispOff = (InterlockedCompareExchange(&ext->DisplayOff, 0, 0) != 0);
        BOOLEAN devSusp = (InterlockedCompareExchange(&ext->Suspended, 0, 0) != 0);
        if (devSusp || dispOff) {
            if (!wasSuspended) {
                ReleaseAllInputs(ext);
                wasSuspended = TRUE;
                emptyIrqStreak = 0;
                WriteRegDword(L"DisplayOff", dispOff ? 1u : 0u);
            }
            /* 息屏或系统挂起期间完全停止 SPI 扫描，100ms 轻休眠实现 0% CPU 占用 */
            SleepMs(100);
            continue;
        }
        /* 合盖检测：GPIO97 采用智能自适配(开机见到高电平才武装,防止 OPPO Pad 4 Pro 裸机 GPIO97=0 或 erhai_pogo_kb 误广播锁死触控) */
        BOOLEAN hallPinLow = FALSE;
        BOOLEAN cbClosed = FALSE;
        if (hallMode != 0u) {
            if (ext->Hall.Regs) {
                BOOLEAN pinHigh = ((ext->Hall.Regs[1] & 1u) != 0);
                if (pinHigh && !ext->HallArmed) {
                    ext->HallArmed = TRUE;
                    WriteRegDword(L"HallArmed", 1u);
                }
                if (ext->HallArmed && !pinHigh) {
                    hallPinLow = TRUE;
                }
            }
            if (ext->HallArmed) {
                cbClosed = (InterlockedCompareExchange(&ext->LidClosedCb, 0, 0) != 0);
            }
        }
        BOOLEAN lidNow = cbClosed || hallPinLow;
        if (lidNow != ext->LidClosed) {
            ext->LidClosed = lidNow;
            WriteRegDword(L"LidClosed", lidNow ? 1u : 0u);
            if (lidNow) ReleaseAllInputs(ext);
        }
        if (InterlockedExchange(&ext->WakeCheckPending, 0) || wasSuspended) {
            wasSuspended = FALSE;
            emptyIrqStreak = 0;
            WriteRegDword(L"DisplayOff", 0u);
            SleepMs(120); /* 等待面板恢复供电与共享 RESET_N 稳定 */
            if (!InterlockedCompareExchange(&ext->StopFlag, 0, 0) &&
                !InterlockedCompareExchange(&ext->Suspended, 0, 0) &&
                !InterlockedCompareExchange(&ext->DisplayOff, 0, 0)) {
                if (!NvtCheckFirmwareAlive(ext)) {
                    ReleaseAllInputs(ext);
                    if (NvtDownloadFirmware(ext)) {
                        ext->WakeReloads++;
                        WriteRegDword(L"WakeReloads", ext->WakeReloads);
                    }
                }
                ArmTouchIrq(ext);
            }
        }
        /* 每 500ms 检查一次注册表 PenType / PalmRejection 变更，支持免重启热切换笔型 */
        ULONGLONG now = NowMs();
        /* 对齐上游 v0.16.0 PenRange::expire：若笔离屏且 0xFF 释放帧丢失，100ms 后强制释放笔尖与防误触 */
        if (ext->PenPrev.Active && ext->PenLastActiveMs && (now - ext->PenLastActiveMs) >= PEN_GONE_MS) {
            SubmitPenRelease(ext);
            ext->PenLost++;
        }
        if (now - ext->LastCfgPollMs >= 500ULL) {
            ext->LastCfgPollMs = now;
            UCHAR wantPen = ReadConfiguredPenType();
            if (wantPen != ext->PenType) {
                ext->PenType = wantPen;
                SubmitPenRelease(ext);
                NvtApplyPenMode(ext, wantPen);
            }
            ext->PalmRejection = ReadConfiguredPalmRejection();
            if ((ext->PenFrames != ext->LastReportedPenFrames || ext->PenLost != ext->LastReportedPenLost) &&
                (now - ext->LastPenDiagMs >= 1000ULL)) {
                ext->LastPenDiagMs = now;
                ext->LastReportedPenFrames = ext->PenFrames;
                ext->LastReportedPenLost = ext->PenLost;
                WriteRegDword(L"PenFrames", ext->PenFrames);
                WriteRegDword(L"PenReleases", ext->PenReleases);
                WriteRegDword(L"PenIdFrames", ext->PenIdFrames);
                WriteRegDword(L"PenBadChecksums", ext->PenBadChecksums);
                WriteRegDword(L"PenLost", ext->PenLost);
            }
        }
        if (!ext->LidClosed && (ext->Irq.Regs[3] & 1u)) {
            ext->Irq.Regs[3] = 0;
            __asm__ volatile("dsb sy" ::: "memory");
            ext->IrqCount++;
            ULONG prevFrames = ext->TouchFrames + ext->PenFrames;
            ProcessTouchIrq(ext);
            if ((ext->TouchFrames + ext->PenFrames) != prevFrames) {
                emptyIrqStreak = 0;
            } else {
                if (emptyIrqStreak < 1000u) emptyIrqStreak++;
            }
            /* 严禁无休眠 continue 死循环烧满单核：有输入保 2ms 高刷新手感，连续空包/粘滞 IRQ 退避至 15ms */
            if (emptyIrqStreak >= 8u) {
                SleepMs(15);
            } else if (emptyIrqStreak >= 3u) {
                SleepMs(4);
            } else {
                SleepMs(2);
            }
            continue;
        }
        /* 自适应轮询间隔：刚有触摸/笔输入 2ms 极致跟手；静置 >=2s 退至 8ms 降功耗；合盖 50ms */
        BOOLEAN activeRecent = ext->PenPrev.Active || (now - ext->LastInputMs < 2000ULL);
        SleepMs(ext->LidClosed ? 50 : (activeRecent ? 2 : 8));
    }

cleanup:
    ReleaseAllInputs(ext);
    PinClose(&ext->Hall, FALSE);
    PinClose(&ext->Irq, TRUE);
    for (int i = 0; i < 4; i++) PinClose(&ext->Bus[i], TRUE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID EvtVhfGetFeature(
    PVOID VhfClientContext,
    VHFOPERATIONHANDLE VhfOperationHandle,
    PVOID VhfOperationContext,
    PHID_XFER_PACKET HidTransferPacket
) {
    UNREFERENCED_PARAMETER(VhfClientContext);
    UNREFERENCED_PARAMETER(VhfOperationContext);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    if (HidTransferPacket && HidTransferPacket->reportId == REPORT_ID_MAXCOUNT && HidTransferPacket->reportBuffer) {
        if (HidTransferPacket->reportBufferLen >= 2) {
            HidTransferPacket->reportBuffer[0] = REPORT_ID_MAXCOUNT;
            HidTransferPacket->reportBuffer[1] = MAX_CONTACTS;
            status = STATUS_SUCCESS;
        } else if (HidTransferPacket->reportBufferLen == 1) {
            HidTransferPacket->reportBuffer[0] = MAX_CONTACTS;
            status = STATUS_SUCCESS;
        }
    }
    VhfAsyncOperationComplete(VhfOperationHandle, status);
}

static NTSTATUS ForwardSyncCompletion(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx) {
    UNREFERENCED_PARAMETER(DevObj);
    if (Irp->PendingReturned) {
        KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS ForwardIrpSync(PDEVICE_OBJECT Lower, PIRP Irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, ForwardSyncCompletion, &ev, TRUE, TRUE, TRUE);
    NTSTATUS st = IoCallDriver(Lower, Irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        st = Irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS StartTouchDevice(ERHAI_TOUCH_EXT *ext) {
    if (ext->Started) return STATUS_SUCCESS;

    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, ext->Self, (USHORT)sizeof(g_HidReportDescriptor), g_HidReportDescriptor);
    cfg.VhfClientContext               = ext;
    cfg.VendorID                       = 0x0603; // Novatek
    cfg.ProductID                      = 0x3653; // NT36536
    cfg.VersionNumber                  = 0x0200; // v2.0 with Active Pen
    cfg.EvtVhfAsyncOperationGetFeature = EvtVhfGetFeature;

    NTSTATUS st = VhfCreate(&cfg, &ext->VhfHandle);
    WriteRegDword(L"VhfCreateStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) return st;

    st = VhfStart(ext->VhfHandle);
    WriteRegDword(L"VhfStartStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) {
        VhfDelete(ext->VhfHandle, TRUE);
        ext->VhfHandle = NULL;
        return st;
    }

    HANDLE hThread = NULL;
    ext->StopFlag = 0;
    ext->Suspended = 0;
    ext->WakeCheckPending = 0;
    {
        UNICODE_STRING cbName;
        OBJECT_ATTRIBUTES cbOa;
        RtlInitUnicodeString(&cbName, L"\\Callback\\ErhaiInputBoost");
        InitializeObjectAttributes(&cbOa, &cbName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        (void)ExCreateCallback(&ext->BoostCb, &cbOa, TRUE, TRUE);
    }
    {
        UNICODE_STRING lidName;
        OBJECT_ATTRIBUTES lidOa;
        RtlInitUnicodeString(&lidName, L"\\Callback\\ErhaiLidState");
        InitializeObjectAttributes(&lidOa, &lidName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&ext->LidCb, &lidOa, TRUE, TRUE)) && ext->LidCb) {
            ext->LidCbReg = ExRegisterCallback(ext->LidCb, LidStateCallback, ext);
        }
    }
    {
        UNICODE_STRING dpName;
        OBJECT_ATTRIBUTES dpOa;
        RtlInitUnicodeString(&dpName, L"\\Callback\\ErhaiDisplayPower");
        InitializeObjectAttributes(&dpOa, &dpName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&ext->DisplayPwrCb, &dpOa, TRUE, TRUE)) && ext->DisplayPwrCb) {
            ext->DisplayPwrCbReg = ExRegisterCallback(ext->DisplayPwrCb, DisplayPowerCallback, ext);
        }
    }
    st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, TouchWorkerThread, ext);
    if (NT_SUCCESS(st)) {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, &ext->ThreadObj, NULL);
        ZwClose(hThread);
    }
    ext->Started = TRUE;
    return STATUS_SUCCESS;
}

static void StopTouchDevice(ERHAI_TOUCH_EXT *ext) {
    if (!ext->Started) return;
    InterlockedExchange(&ext->StopFlag, 1);
    if (ext->ThreadObj) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -30000000LL; /* 3 秒安全超时防止阻塞关机 */
        KeWaitForSingleObject(ext->ThreadObj, Executive, KernelMode, FALSE, &timeout);
        ObDereferenceObject(ext->ThreadObj);
        ext->ThreadObj = NULL;
    }
    if (ext->VhfHandle) {
        VhfDelete(ext->VhfHandle, TRUE);
        ext->VhfHandle = NULL;
    }
    if (ext->DisplayPwrCbReg) {
        ExUnregisterCallback(ext->DisplayPwrCbReg);
        ext->DisplayPwrCbReg = NULL;
    }
    if (ext->DisplayPwrCb) {
        ObDereferenceObject(ext->DisplayPwrCb);
        ext->DisplayPwrCb = NULL;
    }
    if (ext->LidCbReg) {
        ExUnregisterCallback(ext->LidCbReg);
        ext->LidCbReg = NULL;
    }
    if (ext->LidCb) {
        ObDereferenceObject(ext->LidCb);
        ext->LidCb = NULL;
    }
    if (ext->BoostCb) {
        ObDereferenceObject(ext->BoostCb);
        ext->BoostCb = NULL;
    }
    ext->Started = FALSE;
}

static NTSTATUS DispatchPnp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = ForwardIrpSync(ext->LowerDevice, Irp);
        if (NT_SUCCESS(st)) {
            st = StartTouchDevice(ext);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_REMOVE_DEVICE:
        StopTouchDevice(ext);
        IoSkipCurrentIrpStackLocation(Irp);
        st = IoCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DevObj);
        return st;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        if (sp->MinorFunction == IRP_MN_SURPRISE_REMOVAL) StopTouchDevice(ext);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);
    }
}

static NTSTATUS DispatchPower(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    if (sp->MinorFunction == IRP_MN_SET_POWER) {
        if (sp->Parameters.Power.Type == DevicePowerState) {
            if (sp->Parameters.Power.State.DeviceState == PowerDeviceD0) {
                InterlockedExchange(&ext->Suspended, 0);
                InterlockedExchange(&ext->WakeCheckPending, 1);
            } else {
                InterlockedExchange(&ext->Suspended, 1);
            }
        } else if (sp->Parameters.Power.Type == SystemPowerState) {
            if (sp->Parameters.Power.State.SystemState == PowerSystemWorking) {
                InterlockedExchange(&ext->Suspended, 0);
                InterlockedExchange(&ext->WakeCheckPending, 1);
            } else {
                InterlockedExchange(&ext->Suspended, 1);
            }
        }
    }
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS DispatchPassThrough(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)DevObj->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(ERHAI_TOUCH_EXT), NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;

    ERHAI_TOUCH_EXT *ext = (ERHAI_TOUCH_EXT *)fdo->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = fdo;
    ext->Pdo  = Pdo;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    fdo->Flags |= DO_POWER_PAGABLE | DO_BUFFERED_IO;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject) {
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNREFERENCED_PARAMETER(RegistryPath);
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = DispatchPassThrough;
    }
    DriverObject->MajorFunction[IRP_MJ_PNP]   = DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = DispatchPower;
    DriverObject->DriverExtension->AddDevice  = AddDevice;
    DriverObject->DriverUnload                = DriverUnload;
    WriteRegDword(L"DriverEntry", 2);
    return STATUS_SUCCESS;
}
