#pragma once

// Public, UI-agnostic hardware backend for Erhai Control Center.
//
// The API is plain C++20 (no WinRT IDL required) so a C++/WinRT WinUI 3 window
// can include this header and call it directly. All operations are synchronous
// and may perform device I/O; call them from a worker thread. Individual
// methods are safe to call concurrently, but the returned snapshot is not
// atomic across different devices.
//
// All values that Windows or the driver may not report are std::optional.
// An empty optional means "unknown", never zero. A failed call is represented
// by Result<T>::error and never throws for ordinary device/Windows failures.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace Erhai::Hardware
{
// App-level limits for the torch. The current erhai driver accepts a narrower
// runtime range and reports its actual maximum in TorchState::maxMilliamps.
inline constexpr std::uint32_t kTorchMinimumMilliamps = 10u;
inline constexpr std::uint32_t kTorchStepMilliamps = 10u;
inline constexpr std::uint32_t kTorchMaximumMilliamps = 1000u;
inline constexpr std::uint32_t kTorchMaximumTimeoutSeconds = 3600u;

enum class HardwareErrorCode : std::uint32_t
{
    None = 0,
    DeviceUnavailable,  // Device/driver interface is absent or was removed/unloaded.
    DriverNotReady,     // Interface exists but GLINK/torch/pen state is not initialized yet.
    AccessDenied,       // The caller lacks permission to open/query the interface.
    NotSupported,       // The device/driver does not implement the requested operation.
    DeviceFault,        // A driver-reported hardware fault blocks the operation.
    InvalidArgument,    // Caller supplied an argument outside the supported range.
    InvalidData,        // Driver/registry data had an unexpected size or version.
    IoFailure,          // Any other Windows/device I/O failure.
};

struct HardwareError
{
    HardwareErrorCode code = HardwareErrorCode::None;
    std::uint32_t win32Error = 0;  // Raw Win32 error when one is available; 0 otherwise.

    [[nodiscard]] constexpr bool ok() const noexcept { return code == HardwareErrorCode::None; }
    [[nodiscard]] explicit constexpr operator bool() const noexcept { return !ok(); }

    friend constexpr bool operator==(const HardwareError&, const HardwareError&) = default;
};

// Stable English name ("AccessDenied", etc.) for logs and diagnostics.
[[nodiscard]] const wchar_t* HardwareErrorCodeName(HardwareErrorCode code) noexcept;

// English diagnostic text with the raw Win32 error and FormatMessage text.
// Map HardwareErrorCode to localized UI text in the presentation layer.
[[nodiscard]] std::wstring DescribeHardwareError(const HardwareError& error);

template <typename T>
struct Result
{
    T value{};
    HardwareError error{};

    [[nodiscard]] bool ok() const noexcept { return error.ok(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] T& operator*() & noexcept { return value; }
    [[nodiscard]] const T& operator*() const& noexcept { return value; }
    [[nodiscard]] T* operator->() noexcept { return &value; }
    [[nodiscard]] const T* operator->() const noexcept { return &value; }

    [[nodiscard]] static Result success(T result)
    {
        Result output;
        output.value = std::move(result);
        return output;
    }

    [[nodiscard]] static Result failure(HardwareError issue) noexcept
    {
        Result output;
        output.error = issue;
        return output;
    }
};

enum class PowerLine : std::uint8_t
{
    Unknown = 0,
    Offline,
    Online,
};

struct BatteryDetails
{
    std::optional<double> voltageVolts;
    std::optional<double> temperatureCelsius;
    std::optional<std::uint32_t> cycleCount;
    std::optional<double> remainingWh;
    std::optional<double> fullWh;
    std::optional<double> designWh;
};

struct BatteryState
{
    bool present = false;
    std::optional<int> percent;          // 0..100; empty when Windows reports unknown.
    PowerLine powerLine = PowerLine::Unknown;
    bool charging = false;
    bool discharging = false;
    std::optional<double> watts;         // Signed: positive charging, negative discharging.
    std::optional<BatteryDetails> details;  // Populated only when includeDetails is true.

    // Non-empty when battery telemetry (rate/voltage/temperature/capacity/etc.)
    // could not be read completely. The summary fields above can still be valid.
    HardwareError detailError{};
};

// Bit values in TorchState::faults, matching ERHAI_TORCH_STATUS.Faults.
enum class TorchFault : std::uint32_t
{
    None = 0,
    Short = 1u << 0,
    Open = 1u << 1,
    Timeout = 1u << 2,
    Thermal = 1u << 3,
    Current = 1u << 4,
    Voltage = 1u << 5,
};

[[nodiscard]] constexpr bool HasTorchFault(std::uint32_t faults, TorchFault fault) noexcept
{
    return (faults & static_cast<std::uint32_t>(fault)) != 0;
}

struct TorchState
{
    bool available = false;
    bool lit = false;
    std::uint32_t milliamps = 0;        // Current hardware readback; 0 when off.
    std::uint32_t maxMilliamps = 0;     // Driver-reported maximum.
    // 0 when not lit or no deadline was set. It can also be 0 transiently at
    // deadline expiry before the driver's guard turns the LED off, so do not
    // treat 0 as proof that the LED is on without a timeout.
    std::uint32_t remainingSeconds = 0;
    std::uint32_t faults = 0;           // TorchFault bit mask.
    std::uint8_t status1 = 0;
    std::uint8_t status2 = 0;
    std::uint8_t status3 = 0;
    std::uint8_t revision = 0;
    std::uint8_t channelEnabled = 0;
    std::uint8_t moduleEnabled = 0;
    std::uint16_t reserved = 0;

    // Matches the existing app's gating: available, fault-free, and a usable max.
    [[nodiscard]] constexpr bool canTurnOn() const noexcept
    {
        return available && faults == 0 && maxMilliamps >= kTorchMinimumMilliamps;
    }

    [[nodiscard]] constexpr bool canAdjust() const noexcept
    {
        return canTurnOn() && lit;
    }
};

struct TorchSetRequest
{
    bool on = false;

    // For on=true: 0 selects the driver default (the reported maximum). Otherwise
    // the value must be in [10, min(maxMilliamps, 1000)]. Use
    // TorchMilliampsForPercent() to mirror the existing app's brightness slider.
    // Ignored for off=true (the backend always sends 0 mA).
    std::uint32_t milliamps = 0;

    // 0 means no automatic turn-off. Otherwise 1..3600 seconds.
    std::uint32_t timeoutSeconds = 0;
    bool adjustOnly = false;
};

// Clamp to 0..100%, use max(10 mA, max * percent / 100),
// and cap at the driver's reported maximum (and the 1000 mA protocol ceiling).
// Returns 0 when the torch cannot be turned on.
[[nodiscard]] std::uint32_t TorchMilliampsForPercent(const TorchState& status, int percent) noexcept;

struct PenState
{
    bool ready = false;
    bool docked = false;  // ERHAI_PENCHG_STATUS.Present.
    // 0..100; empty for -1 or out-of-range values. Mirrors the C# baseline:
    // only display this when ready && docked. Present and PenSoc can be stale
    // while ready is false or just after an attach, before the first RX frame.
    std::optional<int> batteryPercent;
    std::uint32_t stage = 0;         // Driver diagnostic stage; not all values are documented ABI.
    std::uint32_t chargeStatus = 0;  // Raw CPS8601 0x3E byte; do not map to a charging label yet.
    std::uint16_t chipId = 0;
    std::uint16_t firmwareVersion = 0;
    std::uint32_t txVoltageMillivolts = 0;
    std::uint32_t txCurrentMilliamps = 0;
    std::uint32_t hboostCode = 0;
    std::uint32_t hboostReturn = 0;
    std::uint32_t i2cErrors = 0;
    std::uint32_t irqCount = 0;
    // PenAddr (the pen's Bluetooth MAC) is intentionally not exposed.
};

struct KeyboardState
{
    // true = connected (stage 3, recent valid frames), false = stage 1/2/4,
    // empty = unknown. Stage 4 can be a driver fault rather than simply
    // "detached", and stage 2 means the UART is claimed but no first frame has
    // arrived yet. UI may use rawState to show "connecting"/"not ready" instead
    // of "disconnected" for 2/4. Do not use PnP/HID presence as a substitute.
    std::optional<bool> connected;
    // True only when a well-formed PogoSummaryV1 (version 1, at least 8 bytes)
    // was read. Missing key/value yields success with summaryAvailable=false.
    bool summaryAvailable = false;
    std::uint32_t summaryVersion = 0;
    // Driver stage from PogoSummaryV1: 0=unknown/stopped, 1=idle/unclaimed,
    // 2=UART claimed/no first frame yet, 3=active, 4=fault or stopped (why).
    std::uint32_t rawState = 0;
};

struct CpuMetrics
{
    double usagePercent = 0.0;   // 0..100 across all logical processors.
    double userPercent = 0.0;
    double kernelPercent = 0.0;  // Busy kernel time only (idle excluded).
    std::uint32_t logicalProcessors = 0;
};

struct MemoryMetrics
{
    std::uint64_t totalBytes = 0;
    std::uint64_t availableBytes = 0;
    std::uint64_t usedBytes = 0;
    double usagePercent = 0.0;
    std::optional<std::uint64_t> committedBytes;
    std::optional<std::uint64_t> commitLimitBytes;
};

struct NetworkMetrics
{
    std::wstring name;         // Friendly adapter name, e.g. "Wi-Fi".
    bool wireless = false;
    std::wstring interfaceId;  // Per-boot stable LUID used to detect adapter changes.
    std::optional<std::wstring> ipv4Address;
    std::uint64_t receivedBytes = 0;  // Cumulative since the interface started.
    std::uint64_t sentBytes = 0;
    std::optional<double> downloadBytesPerSecond;  // Receive rate.
    std::optional<double> uploadBytesPerSecond;    // Send rate.
};

struct SystemMetrics
{
    // Empty on the first sample, when counters are unavailable, or when the
    // previous sample is more than 8 seconds old. Memory is available at once.
    std::optional<CpuMetrics> cpu;
    std::optional<MemoryMetrics> memory;
    std::optional<NetworkMetrics> network;
};

class ErhaiHardware final
{
public:
    ErhaiHardware();
    ~ErhaiHardware();

    ErhaiHardware(const ErhaiHardware&) = delete;
    ErhaiHardware& operator=(const ErhaiHardware&) = delete;
    ErhaiHardware(ErhaiHardware&&) noexcept;
    ErhaiHardware& operator=(ErhaiHardware&&) noexcept;

    // Summary comes from GetSystemPowerStatus; telemetry from the battery
    // device interface (IOCTL_BATTERY_QUERY_*). Details are only queried and
    // returned when includeDetails is true. A missing telemetry interface does
    // not fail the summary read; check BatteryState::detailError.
    [[nodiscard]] Result<BatteryState> ReadBattery(bool includeDetails = false);

    // \\.\ErhaiControl IOCTL_ERHAI_TORCH_GET. Serialized with SetTorch().
    [[nodiscard]] Result<TorchState> ReadTorch();

    // Validates against a fresh read, then sends IOCTL_ERHAI_TORCH_SET.
    // Writes are serialized and never retried automatically. On failure or an
    // invalid/short response, call ReadTorch() to reconcile actual hardware state.
    [[nodiscard]] Result<TorchState> SetTorch(const TorchSetRequest& request);

    // \\.\ErhaiControl IOCTL_ERHAI_PENCHG_GET (read-only; no pen commands).
    [[nodiscard]] Result<PenState> ReadPen();

    // Reads PogoSummaryV1 from the POGO keyboard driver's registry key.
    // Read-only; no registry writes.
    [[nodiscard]] Result<KeyboardState> ReadKeyboard();

    // Stateful sampler owned by this instance. Call about once per second:
    // CPU usage and network rates need a previous sample (within 8 seconds).
    // Returns failure only for a Windows memory-query failure; CPU/network can
    // be absent independently and are reported as empty optionals.
    [[nodiscard]] Result<SystemMetrics> ReadSystemMetrics();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace Erhai::Hardware
