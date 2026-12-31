#pragma once

#include <cstdint>
#include <optional>

#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
// Raw summary values from SYSTEM_POWER_STATUS (255 = unknown).
struct BatterySummaryRaw
{
    std::uint8_t acLineStatus = 255;
    std::uint8_t batteryFlags = 255;
    std::uint8_t batteryLifePercent = 255;
};

// Raw values collected from the Windows battery device interface
// (IOCTL_BATTERY_QUERY_TAG / _INFORMATION / _STATUS). Pure-data form so the
// mapping rules can be unit tested without battery hardware.
struct BatteryProbeRaw
{
    bool deviceFound = false;
    HardwareError error{};
    bool capacityRelative = false;
    std::optional<std::uint32_t> powerState;                  // BATTERY_* PowerState flags.
    std::optional<std::uint32_t> capacityMilliwattHours;
    std::optional<std::uint32_t> voltageMillivolts;
    std::optional<std::int32_t> rateMilliwatts;                // Signed; INT32_MIN means unknown.
    std::optional<std::uint32_t> designedCapacityMilliwattHours;
    std::optional<std::uint32_t> fullChargedCapacityMilliwattHours;
    std::optional<std::uint32_t> cycleCount;
    std::optional<std::uint32_t> temperatureDeciKelvin;
};

// Pure mapping from Windows/driver raw data to the public state. Follows the
// existing C# behaviour for percent, AC line, charging and watts, using the
// battery-class IOCTLs instead of WMI for details.
[[nodiscard]] BatteryState ComposeBatteryState(const BatterySummaryRaw& summary, const BatteryProbeRaw& probe,
                                               bool includeDetails) noexcept;

// Reads the summary via GetSystemPowerStatus(), then battery telemetry via
// SetupAPI + battery class IOCTLs. Summary failures are errors; telemetry
// failures are reported in BatteryState::detailError without hiding the summary.
[[nodiscard]] Result<BatteryState> ReadBattery(bool includeDetails);
}  // namespace Erhai::Hardware::Detail
