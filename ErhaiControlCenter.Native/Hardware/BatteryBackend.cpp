#include "BatteryBackend.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <batclass.h>
#include <winioctl.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "HardwareErrors.h"

#pragma comment(lib, "setupapi.lib")

namespace Erhai::Hardware::Detail
{
namespace
{
// GUID_DEVCLASS_BATTERY from devguid.h; defined locally to avoid INITGUID
// linkage tricks in this translation unit.
constexpr GUID kBatteryInterfaceClass = {
    0x72631e54L, 0x78a4, 0x11d0, {0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a}};

constexpr std::uint8_t kAcOffline = 0;
constexpr std::uint8_t kAcOnline = 1;
constexpr std::uint8_t kBatteryFlagCharging = 0x08;
constexpr std::uint8_t kBatteryFlagNoBattery = 0x80;
constexpr std::uint8_t kUnknownByte = 255;
constexpr std::uint32_t kBatteryPowerOnLine = 0x00000001u;
constexpr std::uint32_t kBatteryDischarging = 0x00000002u;
constexpr std::uint32_t kBatteryCharging = 0x00000004u;
constexpr std::int32_t kUnknownRate = std::numeric_limits<std::int32_t>::min();
constexpr std::int32_t kUnknownCurrent = -1;  // Some battery drivers use 0xFFFFFFFF for unknown Rate.
constexpr std::uint32_t kMinTemperatureDeciKelvin = 2000;
constexpr std::uint32_t kMaxTemperatureDeciKelvin = 4000;

[[nodiscard]] HardwareError LastErrorOrGeneric() noexcept
{
    const DWORD error = GetLastError();
    return MakeWin32Error(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
}

[[nodiscard]] HardwareError LastErrorOrUnavailable() noexcept
{
    const DWORD error = GetLastError();
    if (error == ERROR_SUCCESS || error == ERROR_NO_MORE_ITEMS)
        return MakeError(HardwareErrorCode::DeviceUnavailable);
    return MakeWin32Error(error);
}

class DeviceInfoList
{
public:
    explicit DeviceInfoList(HDEVINFO handle) noexcept : handle_(handle) {}
    ~DeviceInfoList()
    {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr)
            SetupDiDestroyDeviceInfoList(handle_);
    }
    DeviceInfoList(const DeviceInfoList&) = delete;
    DeviceInfoList& operator=(const DeviceInfoList&) = delete;

    [[nodiscard]] HDEVINFO get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept
    {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HDEVINFO handle_;
};

class FileHandle
{
public:
    explicit FileHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~FileHandle()
    {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr)
            CloseHandle(handle_);
    }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept
    {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_;
};

[[nodiscard]] HardwareError QueryBatteryTag(HANDLE battery, ULONG& tag) noexcept
{
    ULONG waitMilliseconds = 0;  // Do not block the UI polling thread.
    DWORD returned = 0;
    tag = 0;
    if (DeviceIoControl(battery, IOCTL_BATTERY_QUERY_TAG, &waitMilliseconds, sizeof(waitMilliseconds), &tag,
                        sizeof(tag), &returned, nullptr) == FALSE)
    {
        return LastErrorOrGeneric();
    }
    if (returned < sizeof(tag))
        return MakeError(HardwareErrorCode::InvalidData);
    return {};
}

[[nodiscard]] HardwareError QueryBatteryInformation(HANDLE battery, ULONG tag, BATTERY_INFORMATION& info) noexcept
{
    BATTERY_QUERY_INFORMATION query{};
    query.BatteryTag = tag;
    query.InformationLevel = BatteryInformation;
    query.AtRate = 0;
    std::memset(&info, 0, sizeof(info));
    DWORD returned = 0;
    if (DeviceIoControl(battery, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query), &info, sizeof(info),
                        &returned, nullptr) == FALSE)
    {
        return LastErrorOrGeneric();
    }
    if (returned < sizeof(info))
        return MakeError(HardwareErrorCode::InvalidData);
    return {};
}

[[nodiscard]] HardwareError QueryBatteryStatus(HANDLE battery, ULONG tag, BATTERY_STATUS& status) noexcept
{
    BATTERY_WAIT_STATUS wait{};
    wait.BatteryTag = tag;
    wait.Timeout = 0;  // Return the current state immediately; no change notification.
    std::memset(&status, 0, sizeof(status));
    DWORD returned = 0;
    if (DeviceIoControl(battery, IOCTL_BATTERY_QUERY_STATUS, &wait, sizeof(wait), &status, sizeof(status),
                        &returned, nullptr) == FALSE)
    {
        return LastErrorOrGeneric();
    }
    if (returned < sizeof(status))
        return MakeError(HardwareErrorCode::InvalidData);
    return {};
}

[[nodiscard]] HardwareError QueryBatteryTemperature(HANDLE battery, ULONG tag, ULONG& temperature) noexcept
{
    BATTERY_QUERY_INFORMATION query{};
    query.BatteryTag = tag;
    query.InformationLevel = BatteryTemperature;
    query.AtRate = 0;
    temperature = 0;
    DWORD returned = 0;
    if (DeviceIoControl(battery, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query), &temperature,
                        sizeof(temperature), &returned, nullptr) == FALSE)
    {
        return LastErrorOrGeneric();
    }
    if (returned < sizeof(temperature))
        return MakeError(HardwareErrorCode::InvalidData);
    return {};
}

[[nodiscard]] HardwareError GetBatteryPath(HDEVINFO devices, SP_DEVICE_INTERFACE_DATA& interfaceData,
                                           std::wstring& path)
{
    DWORD required = 0;
    if (SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, nullptr, 0, &required, nullptr) != FALSE)
        return MakeError(HardwareErrorCode::InvalidData);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return LastErrorOrGeneric();

    // uint64_t storage keeps the variable-length detail structure 8-byte aligned.
    std::vector<std::uint64_t> storage((static_cast<std::size_t>(required) + sizeof(std::uint64_t) - 1) /
                                       sizeof(std::uint64_t));
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    if (SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, detail, required, nullptr, nullptr) == FALSE)
        return LastErrorOrGeneric();
    path.assign(detail->DevicePath);
    return {};
}

[[nodiscard]] BatteryProbeRaw ProbeBatteryDevices(bool includeDetails)
{
    BatteryProbeRaw result;
    HardwareError firstFailure{};

    DeviceInfoList devices(SetupDiGetClassDevsW(&kBatteryInterfaceClass, nullptr, nullptr,
                                               DIGCF_PRESENT | DIGCF_DEVICEINTERFACE));
    if (!devices.valid())
    {
        result.error = LastErrorOrUnavailable();
        return result;
    }

    for (DWORD index = 0;; ++index)
    {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (SetupDiEnumDeviceInterfaces(devices.get(), nullptr, &kBatteryInterfaceClass, index, &interfaceData) ==
            FALSE)
        {
            const DWORD error = GetLastError();
            if (error != ERROR_NO_MORE_ITEMS && firstFailure.ok())
                firstFailure = MakeWin32Error(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
            break;
        }

        std::wstring path;
        HardwareError step = GetBatteryPath(devices.get(), interfaceData, path);
        if (!step.ok())
        {
            if (firstFailure.ok())
                firstFailure = step;
            continue;
        }

        // Match the documented battery sample: try read/write first, then fall
        // back to read-only. Query IOCTLs only need FILE_READ_ACCESS, but some
        // battery-class stacks reject a read-only handle.
        HANDLE rawHandle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        if (rawHandle == INVALID_HANDLE_VALUE)
        {
            rawHandle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        FileHandle battery(rawHandle);
        if (!battery.valid())
        {
            if (firstFailure.ok())
                firstFailure = LastErrorOrGeneric();
            continue;
        }

        ULONG tag = 0;
        step = QueryBatteryTag(battery.get(), tag);
        if (!step.ok())
        {
            if (firstFailure.ok())
                firstFailure = step;
            continue;
        }
        if (tag == 0)
            continue;  // No battery in this slot.

        BATTERY_INFORMATION info{};
        const HardwareError infoError = QueryBatteryInformation(battery.get(), tag, info);

        // Prefer the system battery if another battery-class device is present.
        // If the optional information query fails, still use a valid status read.
        if (infoError.ok() && (info.Capabilities & BATTERY_SYSTEM_BATTERY) == 0)
            continue;

        BATTERY_STATUS status{};
        step = QueryBatteryStatus(battery.get(), tag, status);
        if (!step.ok())
        {
            if (firstFailure.ok())
                firstFailure = step;
            continue;
        }

        BatteryProbeRaw candidate;
        candidate.deviceFound = true;
        candidate.powerState = status.PowerState;

        if (status.Capacity != BATTERY_UNKNOWN_CAPACITY)
            candidate.capacityMilliwattHours = status.Capacity;
        if (status.Voltage != BATTERY_UNKNOWN_VOLTAGE && status.Voltage > 0)
            candidate.voltageMillivolts = status.Voltage;
        if (static_cast<std::uint32_t>(status.Rate) != BATTERY_UNKNOWN_RATE)
            candidate.rateMilliwatts = static_cast<std::int32_t>(status.Rate);

        if (infoError.ok())
        {
            candidate.capacityRelative = (info.Capabilities & BATTERY_CAPACITY_RELATIVE) != 0;
            if (info.DesignedCapacity > 0)
                candidate.designedCapacityMilliwattHours = info.DesignedCapacity;
            if (info.FullChargedCapacity > 0)
                candidate.fullChargedCapacityMilliwattHours = info.FullChargedCapacity;
            candidate.cycleCount = info.CycleCount;
        }
        else
        {
            // The information block carries cycle/capacity values and its
            // failure also indicates an unavailable/stale battery snapshot.
            // Surface it while keeping any partial status telemetry.
            candidate.error = infoError;
        }

        if (includeDetails)
        {
            ULONG temperatureDeciKelvin = 0;
            if (QueryBatteryTemperature(battery.get(), tag, temperatureDeciKelvin).ok())
                candidate.temperatureDeciKelvin = temperatureDeciKelvin;
            // Temperature is optional and may be unsupported; leave it empty.
        }

        return candidate;
    }

    result.error = firstFailure.ok() ? MakeError(HardwareErrorCode::DeviceUnavailable) : firstFailure;
    return result;
}
}  // namespace

BatteryState ComposeBatteryState(const BatterySummaryRaw& summary, const BatteryProbeRaw& probe,
                                 bool includeDetails) noexcept
{
    BatteryState state;
    state.powerLine = summary.acLineStatus == kAcOffline   ? PowerLine::Offline
                      : summary.acLineStatus == kAcOnline ? PowerLine::Online
                                                          : PowerLine::Unknown;

    const bool flagsKnown = summary.batteryFlags != kUnknownByte;
    const bool noBattery = flagsKnown && (summary.batteryFlags & kBatteryFlagNoBattery) != 0;
    // C# baseline: a no-battery/unknown flag (including 0x80 in 255) suppresses
    // the percentage even if the byte itself looks numerically valid.
    if (summary.batteryLifePercent <= 100 && (summary.batteryFlags & kBatteryFlagNoBattery) == 0)
        state.percent = static_cast<int>(summary.batteryLifePercent);

    const bool summaryCharging = flagsKnown && (summary.batteryFlags & kBatteryFlagCharging) != 0;
    const bool rawCharging =
        probe.powerState.has_value() && (*probe.powerState & kBatteryCharging) != 0;
    const bool rawDischarging =
        probe.powerState.has_value() && (*probe.powerState & kBatteryDischarging) != 0;

    state.present = probe.deviceFound || state.percent.has_value() || (flagsKnown && !noBattery);
    // Keep the displayed charging label tied to SYSTEM_POWER_STATUS, as in the
    // C# baseline. The raw battery PowerState may differ briefly; it still
    // drives the sign of watts and the discharging flag.
    state.charging = summaryCharging;
    state.discharging = !state.charging && rawDischarging;
    if (!probe.powerState.has_value())
    {
        state.discharging = !state.charging && state.present && state.powerLine == PowerLine::Offline;
    }

    if (probe.rateMilliwatts.has_value())
    {
        const std::int32_t rate = *probe.rateMilliwatts;
        if (rate != kUnknownRate && rate != kUnknownCurrent)
        {
            double watts = static_cast<double>(rate) / 1000.0;
            if (state.charging || rawCharging)
                watts = std::abs(watts);
            else if (state.discharging)
                watts = -std::abs(watts);
            if (rate == 0)
                watts = 0.0;  // Avoid a negative zero while idle.
            state.watts = watts;
        }
    }

    state.detailError = probe.error;
    if (!probe.deviceFound && state.detailError.ok())
        state.detailError = MakeError(HardwareErrorCode::DeviceUnavailable);

    if (includeDetails && probe.deviceFound)
    {
        BatteryDetails details;
        if (probe.voltageMillivolts.has_value() && *probe.voltageMillivolts > 0)
            details.voltageVolts = static_cast<double>(*probe.voltageMillivolts) / 1000.0;
        if (probe.temperatureDeciKelvin.has_value() &&
            *probe.temperatureDeciKelvin >= kMinTemperatureDeciKelvin &&
            *probe.temperatureDeciKelvin <= kMaxTemperatureDeciKelvin)
        {
            details.temperatureCelsius = static_cast<double>(*probe.temperatureDeciKelvin) / 10.0 - 273.15;
        }
        if (probe.cycleCount.has_value())
            details.cycleCount = *probe.cycleCount;

        // Capacity values are only Wh on the erhai battery driver when the
        // relative-capacity flag is clear. Do not present unitless/relative
        // values as watt-hours on other battery hardware.
        if (!probe.capacityRelative)
        {
            if (probe.capacityMilliwattHours.has_value())
                details.remainingWh = static_cast<double>(*probe.capacityMilliwattHours) / 1000.0;
            if (probe.fullChargedCapacityMilliwattHours.has_value() &&
                *probe.fullChargedCapacityMilliwattHours > 0)
            {
                details.fullWh = static_cast<double>(*probe.fullChargedCapacityMilliwattHours) / 1000.0;
            }
            if (probe.designedCapacityMilliwattHours.has_value() &&
                *probe.designedCapacityMilliwattHours > 0)
            {
                details.designWh = static_cast<double>(*probe.designedCapacityMilliwattHours) / 1000.0;
            }
        }
        state.details = details;
    }
    return state;
}

Result<BatteryState> ReadBattery(bool includeDetails)
{
    SYSTEM_POWER_STATUS system{};
    if (GetSystemPowerStatus(&system) == FALSE)
        return Result<BatteryState>::failure(LastErrorOrGeneric());

    BatterySummaryRaw summary;
    summary.acLineStatus = system.ACLineStatus;
    summary.batteryFlags = system.BatteryFlag;
    summary.batteryLifePercent = system.BatteryLifePercent;

    const BatteryProbeRaw probe = ProbeBatteryDevices(includeDetails);
    return Result<BatteryState>::success(ComposeBatteryState(summary, probe, includeDetails));
}
}  // namespace Erhai::Hardware::Detail
