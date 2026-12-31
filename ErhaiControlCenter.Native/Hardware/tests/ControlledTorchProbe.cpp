// Authorized, bounded torch SET validation probe. It only writes when:
//   - the initial GET succeeds, the torch is available, NOT lit, fault-free,
//     and reports a max current >= 20 mA; and
//   - the request is 20 mA with a 3 second driver timeout.
// It immediately reads back and sends OFF, then confirms OFF. If OFF fails the
// driver's 3-second deadline is the safety backstop and the probe polls for up
// to 5 seconds. It never touches the registry, pen commands, or app process.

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

constexpr std::uint32_t kRequestedMilliamps = 20;
constexpr std::uint32_t kRequestedTimeoutSeconds = 3;
constexpr std::uint32_t kMaxOnTimeMs = 3000;

std::string Bool(bool value)
{
    return value ? "true" : "false";
}

std::string JsonString(std::wstring_view value)
{
    std::string out;
    out.push_back('"');
    for (wchar_t character : value)
    {
        const std::uint32_t codepoint = static_cast<std::uint32_t>(character);
        if (codepoint == '"')
            out += "\\\"";
        else if (codepoint == '\\')
            out += "\\\\";
        else if (codepoint == '\n')
            out += "\\n";
        else if (codepoint == '\r')
            out += "\\r";
        else if (codepoint == '\t')
            out += "\\t";
        else if (codepoint >= 0x20 && codepoint <= 0x7E)
            out.push_back(static_cast<char>(codepoint));
        else
        {
            std::ostringstream escaped;
            escaped << "\\u" << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << codepoint;
            out += escaped.str();
        }
    }
    out.push_back('"');
    return out;
}

std::string ErrorJson(const HardwareError& error)
{
    return "{\"code\":" + JsonString(HardwareErrorCodeName(error.code)) + ",\"win32\":" +
           std::to_string(error.win32Error) + "}";
}

std::string AsciiCodeName(HardwareErrorCode code)
{
    std::string out;
    for (wchar_t character : std::wstring_view(HardwareErrorCodeName(code)))
        out.push_back(character >= 0 && character <= 0x7F ? static_cast<char>(character) : '?');
    return out;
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
            << ",\"revision\":" << static_cast<unsigned>(state.revision)
            << ",\"canTurnOn\":" << Bool(state.canTurnOn()) << ",\"canAdjust\":" << Bool(state.canAdjust())
            << "}";
    }
    out << "}";
    return out.str();
}

std::string StatusSummary(const Result<TorchState>& result)
{
    if (!result)
        return "error=" + AsciiCodeName(result.error.code) + "/" +
               std::to_string(result.error.win32Error);
    const TorchState& state = *result;
    return "lit=" + Bool(state.lit) + ",ma=" + std::to_string(state.milliamps) +
           ",remaining=" + std::to_string(state.remainingSeconds) + ",faults=" + std::to_string(state.faults) +
           ",available=" + Bool(state.available);
}
}  // namespace

int main()
{
    ErhaiHardware hardware;
    const auto before = hardware.ReadTorch();
    const bool eligible = before && before->available && !before->lit && before->faults == 0 &&
                          before->maxMilliamps >= kTorchMinimumMilliamps;

    Result<TorchState> onResult;
    Result<TorchState> afterOn;
    Result<TorchState> offResult;
    Result<TorchState> afterOff;
    Result<TorchState> finalState;
    bool attempted = false;
    bool offAttempted = false;
    bool confirmedOff = false;
    bool waitLoopUsed = false;
    std::uint64_t onToOffMs = 0;
    std::uint64_t totalMs = 0;

    if (eligible)
    {
        attempted = true;
        const auto started = std::chrono::steady_clock::now();
        onResult = hardware.SetTorch(TorchSetRequest{true, kRequestedMilliamps, kRequestedTimeoutSeconds});
        afterOn = hardware.ReadTorch();
        offResult = hardware.SetTorch(TorchSetRequest{false, 0, 0});
        offAttempted = true;
        const auto offAttemptDone = std::chrono::steady_clock::now();
        onToOffMs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(offAttemptDone - started).count());
        afterOff = hardware.ReadTorch();
        finalState = afterOff;
        confirmedOff = afterOff && !afterOff->lit;

        if (!confirmedOff)
        {
            // Immediate OFF did not confirm. The driver has a 3 second
            // deadline; poll for up to 5 seconds and retry OFF if still lit.
            waitLoopUsed = true;
            for (int attempt = 0; attempt < 20; ++attempt)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                auto current = hardware.ReadTorch();
                if (current)
                    finalState = current;
                if (current && !current->lit)
                {
                    confirmedOff = true;
                    break;
                }
                if (current && current->available && attempt >= 3)
                {
                    const auto retry = hardware.SetTorch(TorchSetRequest{false, 0, 0});
                    offAttempted = true;
                    auto retryRead = hardware.ReadTorch();
                    if (retryRead)
                        finalState = retryRead;
                    if (retryRead && !retryRead->lit)
                    {
                        confirmedOff = true;
                        break;
                    }
                }
            }
        }
        totalMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now() - started)
                                                 .count());
    }

    const char* verdict = !eligible ? "not-eligible-no-write" : confirmedOff ? "confirmed-off" : "not-confirmed-off";
    std::ostringstream out;
    out << "{"
        << "\"probe\":\"erhai-torch-controlled-set-v1\","
        << "\"verdict\":\"" << verdict << "\","
        << "\"writesAttempted\":" << Bool(attempted) << ","
        << "\"request\":{\"on\":true,\"milliamps\":" << kRequestedMilliamps
        << ",\"timeoutSeconds\":" << kRequestedTimeoutSeconds << "},"
        << "\"maxAuthorizedOnMilliseconds\":" << kMaxOnTimeMs << ","
        << "\"before\":" << TorchJson(before);
    if (attempted)
    {
        out << ",\"onResult\":" << TorchJson(onResult) << ",\"afterOn\":" << TorchJson(afterOn)
            << ",\"offResult\":" << TorchJson(offResult) << ",\"afterOff\":" << TorchJson(afterOff)
            << ",\"final\":" << TorchJson(finalState);
    }
    out << ",\"offAttempted\":" << Bool(offAttempted) << ",\"waitLoopUsed\":" << Bool(waitLoopUsed)
        << ",\"confirmedOff\":" << Bool(confirmedOff) << ",\"onToOffMilliseconds\":" << onToOffMs
        << ",\"totalMilliseconds\":" << totalMs << "}\n";
    std::cout << out.str();

    std::cout << "# before: " << StatusSummary(before) << "\n";
    if (attempted)
    {
        std::cout << "# onResult: " << StatusSummary(onResult) << "\n";
        std::cout << "# afterOn: " << StatusSummary(afterOn) << "\n";
        std::cout << "# offResult: " << StatusSummary(offResult) << "\n";
        std::cout << "# afterOff: " << StatusSummary(afterOff) << "\n";
        std::cout << "# final: " << StatusSummary(finalState) << "\n";
    }

    if (!eligible)
        return 2;
    return confirmedOff ? 0 : 3;
}
