// Console probe for target hardware validation. READ-ONLY: it never calls
// SetTorch, never sends pen commands and never writes the registry. Output is
// a single ASCII JSON document (non-ASCII strings are \u-escaped) so it can be
// captured through Orches/SSH without code-page ambiguity.

#include <chrono>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>

#include "../ErhaiHardware.h"

namespace
{
using namespace Erhai::Hardware;

std::string Bool(bool value)
{
    return value ? "true" : "false";
}

std::string JsonString(std::wstring_view value)
{
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        std::uint32_t codepoint = static_cast<std::uint32_t>(value[i]);
        if (codepoint >= 0xD800 && codepoint <= 0xDBFF && i + 1 < value.size())
        {
            const std::uint32_t low = static_cast<std::uint32_t>(value[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF)
            {
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }

        if (codepoint == '"')
            out += "\\\"";
        else if (codepoint == '\\')
            out += "\\\\";
        else if (codepoint == '\b')
            out += "\\b";
        else if (codepoint == '\f')
            out += "\\f";
        else if (codepoint == '\n')
            out += "\\n";
        else if (codepoint == '\r')
            out += "\\r";
        else if (codepoint == '\t')
            out += "\\t";
        else if (codepoint >= 0x20 && codepoint <= 0x7E)
            out.push_back(static_cast<char>(codepoint));
        else if (codepoint <= 0xFFFF)
        {
            std::ostringstream escaped;
            escaped << "\\u" << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << codepoint;
            out += escaped.str();
        }
        else
        {
            const std::uint32_t adjusted = codepoint - 0x10000;
            const std::uint32_t high = 0xD800 + (adjusted >> 10);
            const std::uint32_t low = 0xDC00 + (adjusted & 0x3FF);
            std::ostringstream escaped;
            escaped << "\\u" << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << high << "\\u"
                    << std::setw(4) << std::setfill('0') << low;
            out += escaped.str();
        }
    }
    out.push_back('"');
    return out;
}

std::string Number(double value)
{
    std::ostringstream out;
    out << std::setprecision(12) << value;
    return out.str();
}

template <typename T>
std::string OptionalNumber(const std::optional<T>& value)
{
    if (!value)
        return "null";
    if constexpr (std::is_same_v<T, bool>)
        return Bool(*value);
    else
        return Number(static_cast<double>(*value));
}

std::string OptionalInt(const std::optional<int>& value)
{
    return value ? std::to_string(*value) : "null";
}

std::string OptionalUInt(const std::optional<std::uint32_t>& value)
{
    return value ? std::to_string(*value) : "null";
}

std::string OptionalString(const std::optional<std::wstring>& value)
{
    return value ? JsonString(*value) : "null";
}

std::string ErrorJson(const HardwareError& error)
{
    return "{\"code\":" + JsonString(HardwareErrorCodeName(error.code)) + ",\"win32\":" +
           std::to_string(error.win32Error) + "}";
}

const wchar_t* PowerLineName(PowerLine line)
{
    switch (line)
    {
    case PowerLine::Offline:
        return L"Offline";
    case PowerLine::Online:
        return L"Online";
    case PowerLine::Unknown:
    default:
        return L"Unknown";
    }
}

std::string DetailsJson(const BatteryDetails& details)
{
    std::ostringstream out;
    out << "{\"voltageVolts\":" << OptionalNumber(details.voltageVolts)
        << ",\"temperatureCelsius\":" << OptionalNumber(details.temperatureCelsius)
        << ",\"cycleCount\":" << OptionalUInt(details.cycleCount)
        << ",\"remainingWh\":" << OptionalNumber(details.remainingWh)
        << ",\"fullWh\":" << OptionalNumber(details.fullWh)
        << ",\"designWh\":" << OptionalNumber(details.designWh) << "}";
    return out.str();
}

std::string BatteryJson(const Result<BatteryState>& result)
{
    std::ostringstream out;
    out << "{\"ok\":" << Bool(result.ok()) << ",\"error\":" << ErrorJson(result.error);
    if (result)
    {
        const BatteryState& state = *result;
        out << ",\"value\":{\"present\":" << Bool(state.present)
            << ",\"percent\":" << OptionalInt(state.percent)
            << ",\"powerLine\":" << JsonString(PowerLineName(state.powerLine))
            << ",\"charging\":" << Bool(state.charging) << ",\"discharging\":" << Bool(state.discharging)
            << ",\"watts\":" << OptionalNumber(state.watts)
            << ",\"details\":" << (state.details ? DetailsJson(*state.details) : "null")
            << ",\"detailError\":" << ErrorJson(state.detailError) << "}";
    }
    out << "}";
    return out.str();
}

std::string TorchJson(const Result<TorchState>& result)
{
    std::ostringstream out;
    out << "{\"ok\":" << Bool(result.ok()) << ",\"error\":" << ErrorJson(result.error);
    if (result)
    {
        const TorchState& state = *result;
        out << ",\"value\":{\"available\":" << Bool(state.available) << ",\"lit\":" << Bool(state.lit)
            << ",\"milliamps\":" << state.milliamps << ",\"maxMilliamps\":" << state.maxMilliamps
            << ",\"remainingSeconds\":" << state.remainingSeconds << ",\"faults\":" << state.faults
            << ",\"status1\":" << static_cast<unsigned>(state.status1)
            << ",\"status2\":" << static_cast<unsigned>(state.status2)
            << ",\"status3\":" << static_cast<unsigned>(state.status3)
            << ",\"revision\":" << static_cast<unsigned>(state.revision)
            << ",\"channelEnabled\":" << static_cast<unsigned>(state.channelEnabled)
            << ",\"moduleEnabled\":" << static_cast<unsigned>(state.moduleEnabled)
            << ",\"reserved\":" << state.reserved << ",\"canTurnOn\":" << Bool(state.canTurnOn())
            << ",\"canAdjust\":" << Bool(state.canAdjust()) << "}";
    }
    out << "}";
    return out.str();
}

std::string PenJson(const Result<PenState>& result)
{
    std::ostringstream out;
    out << "{\"ok\":" << Bool(result.ok()) << ",\"error\":" << ErrorJson(result.error);
    if (result)
    {
        const PenState& state = *result;
        out << ",\"value\":{\"ready\":" << Bool(state.ready) << ",\"docked\":" << Bool(state.docked)
            << ",\"batteryPercent\":" << OptionalInt(state.batteryPercent) << ",\"stage\":" << state.stage
            << ",\"chargeStatus\":" << state.chargeStatus << ",\"chipId\":" << state.chipId
            << ",\"firmwareVersion\":" << state.firmwareVersion
            << ",\"txVoltageMillivolts\":" << state.txVoltageMillivolts
            << ",\"txCurrentMilliamps\":" << state.txCurrentMilliamps << ",\"hboostCode\":" << state.hboostCode
            << ",\"hboostReturn\":" << state.hboostReturn << ",\"i2cErrors\":" << state.i2cErrors
            << ",\"irqCount\":" << state.irqCount << "}";
    }
    out << "}";
    return out.str();
}

std::string KeyboardJson(const Result<KeyboardState>& result)
{
    std::ostringstream out;
    out << "{\"ok\":" << Bool(result.ok()) << ",\"error\":" << ErrorJson(result.error);
    if (result)
    {
        const KeyboardState& state = *result;
        out << ",\"value\":{\"connected\":" << OptionalNumber(state.connected)
            << ",\"summaryAvailable\":" << Bool(state.summaryAvailable)
            << ",\"summaryVersion\":" << state.summaryVersion << ",\"rawState\":" << state.rawState << "}";
    }
    out << "}";
    return out.str();
}

std::string MetricsJson(const Result<SystemMetrics>& result)
{
    std::ostringstream out;
    out << "{\"ok\":" << Bool(result.ok()) << ",\"error\":" << ErrorJson(result.error);
    if (result)
    {
        const SystemMetrics& metrics = *result;
        out << ",\"value\":{\"cpu\":";
        if (metrics.cpu)
        {
            out << "{\"usagePercent\":" << Number(metrics.cpu->usagePercent)
                << ",\"userPercent\":" << Number(metrics.cpu->userPercent)
                << ",\"kernelPercent\":" << Number(metrics.cpu->kernelPercent)
                << ",\"logicalProcessors\":" << metrics.cpu->logicalProcessors << "}";
        }
        else
        {
            out << "null";
        }
        out << ",\"memory\":";
        if (metrics.memory)
        {
            out << "{\"totalBytes\":" << metrics.memory->totalBytes
                << ",\"availableBytes\":" << metrics.memory->availableBytes
                << ",\"usedBytes\":" << metrics.memory->usedBytes
                << ",\"usagePercent\":" << Number(metrics.memory->usagePercent) << ",\"committedBytes\":"
                << OptionalNumber(metrics.memory->committedBytes) << ",\"commitLimitBytes\":"
                << OptionalNumber(metrics.memory->commitLimitBytes) << "}";
        }
        else
        {
            out << "null";
        }
        out << ",\"network\":";
        if (metrics.network)
        {
            out << "{\"name\":" << JsonString(metrics.network->name)
                << ",\"interfaceId\":" << JsonString(metrics.network->interfaceId)
                << ",\"ipv4Address\":" << OptionalString(metrics.network->ipv4Address)
                << ",\"receivedBytes\":" << metrics.network->receivedBytes
                << ",\"sentBytes\":" << metrics.network->sentBytes
                << ",\"downloadBytesPerSecond\":" << OptionalNumber(metrics.network->downloadBytesPerSecond)
                << ",\"uploadBytesPerSecond\":" << OptionalNumber(metrics.network->uploadBytesPerSecond) << "}";
        }
        else
        {
            out << "null";
        }
        out << "}";
    }
    out << "}";
    return out.str();
}
}  // namespace

int main()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_s(&utc, &seconds);
    std::ostringstream timestamp;
    timestamp << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    const std::string timestampText = timestamp.str();

    ErhaiHardware hardware;
    const auto battery = hardware.ReadBattery(true);
    const auto torch = hardware.ReadTorch();
    const auto pen = hardware.ReadPen();
    const auto keyboard = hardware.ReadKeyboard();

    ErhaiHardware monitor;
    const auto metricsFirst = monitor.ReadSystemMetrics();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    const auto metricsSecond = monitor.ReadSystemMetrics();

    std::ostringstream out;
    out << "{"
        << "\"probe\":\"erhai-hardware-readonly-v1\","
#ifdef _M_ARM64
        << "\"architecture\":\"arm64\","
#else
        << "\"architecture\":\"x64\","
#endif
        << "\"timestampUtc\":" << JsonString(std::wstring(timestampText.begin(), timestampText.end())) << ","
        << "\"writesAttempted\":false,"
        << "\"battery\":" << BatteryJson(battery) << ","
        << "\"torch\":" << TorchJson(torch) << ","
        << "\"pen\":" << PenJson(pen) << ","
        << "\"keyboard\":" << KeyboardJson(keyboard) << ","
        << "\"metricsFirst\":" << MetricsJson(metricsFirst) << ","
        << "\"metricsSecond\":" << MetricsJson(metricsSecond) << "}\n";
    std::cout << out.str();
    return 0;
}
