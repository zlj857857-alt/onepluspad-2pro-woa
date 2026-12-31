// Standalone unit + read-only smoke tests for the Erhai hardware backend.
// Built without WinUI/Windows App SDK; see run-tests.ps1. No test performs a
// torch write against real hardware: SetTorch is exercised only with a fake
// ErhaiControl transport.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "../BatteryBackend.h"
#include "../ErhaiHardware.h"
#include "../HardwareAbi.h"
#include "../HardwareErrors.h"
#include "../KeyboardBackend.h"
#include "../PenBackend.h"
#include "../SystemMetrics.h"
#include "../TorchBackend.h"

// CHECK() is intentionally used with compile-time ABI constants; MSVC warns
// C4127 for those constant conditions. Production code is compiled without
// this suppression (separate translation units, /W4 /WX).
#pragma warning(disable : 4127)

namespace
{
int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                         \
    do                                                                                           \
    {                                                                                            \
        ++g_checks;                                                                              \
        if (!(condition))                                                                        \
        {                                                                                        \
            ++g_failures;                                                                        \
            std::cerr << "    FAIL " << __FILE__ << ":" << __LINE__ << "  " #condition << "\n"; \
        }                                                                                        \
    } while (false)

using namespace Erhai::Hardware;
using namespace Erhai::Hardware::Detail;

bool Near(double actual, double expected, double epsilon = 1e-9)
{
    return std::abs(actual - expected) <= epsilon;
}

std::string Utf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string output(static_cast<std::size_t>(std::max(size, 0)), '\0');
    if (size > 0)
    {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), output.data(), size, nullptr,
                            nullptr);
    }
    return output;
}

void PrintWide(const std::wstring& line)
{
    std::cout << Utf8(line) << "\n";
}

template <typename T>
std::vector<std::byte> BytesOf(const T& value)
{
    std::vector<std::byte> bytes(sizeof(T));
    std::memcpy(bytes.data(), &value, sizeof(T));
    return bytes;
}

std::vector<std::byte> TorchBytes(std::uint32_t available, std::uint32_t lit, std::uint32_t milliamps,
                                  std::uint32_t maximum, std::uint32_t remaining, std::uint32_t faults)
{
    Abi::TorchStatusWire raw{};
    raw.available = available;
    raw.lit = lit;
    raw.milliamps = milliamps;
    raw.maxMilliamps = maximum;
    raw.remainingSeconds = remaining;
    raw.faults = faults;
    raw.status1 = 0x11;
    raw.status2 = 0x22;
    raw.status3 = 0x33;
    raw.revision = 2;
    raw.channelEnabled = 0x03;
    raw.moduleEnabled = 0x80;
    raw.reserved = 0x1234;
    return BytesOf(raw);
}

std::vector<std::byte> PenBytes(std::int32_t percent)
{
    Abi::PenStatusWire raw{};
    raw.ready = 1;
    raw.present = 1;
    raw.chipId = 0x1234;
    raw.firmwareVersion = 0x0102;
    raw.batteryPercent = percent;
    raw.penAddress = 0x112233445566ULL;
    raw.txVoltageMillivolts = 5000;
    raw.txCurrentMilliamps = 100;
    raw.hboostCode = 7;
    raw.hboostReturn = 8;
    raw.i2cErrors = 9;
    raw.irqCount = 10;
    raw.stage = 3;
    raw.chargeStatus = 2;
    return BytesOf(raw);
}

struct FakeReply
{
    HardwareError error{};
    std::vector<std::byte> output;
    std::optional<std::size_t> transferred;
};

FakeReply OkReply(std::vector<std::byte> output)
{
    return FakeReply{{}, std::move(output), std::nullopt};
}

FakeReply ErrorReply(HardwareErrorCode code, std::uint32_t win32Error = 0)
{
    return FakeReply{HardwareError{code, win32Error}, {}, std::nullopt};
}

class FakeTransport final : public IErhaiControlTransport
{
public:
    struct Call
    {
        std::uint32_t ioctl = 0;
        bool writeAccess = false;
        std::vector<std::byte> input;
        std::size_t outputSize = 0;
    };

    std::deque<FakeReply> replies;
    std::vector<Call> calls;

    IoResult Invoke(std::uint32_t ioctlCode, std::span<const std::byte> input, std::span<std::byte> output,
                    bool writeAccess) override
    {
        calls.push_back(Call{ioctlCode, writeAccess, std::vector<std::byte>(input.begin(), input.end()),
                             output.size()});
        if (replies.empty())
            return IoResult{HardwareError{HardwareErrorCode::IoFailure, 999}, 0};

        FakeReply reply = std::move(replies.front());
        replies.pop_front();
        if (!reply.error.ok())
            return IoResult{reply.error, 0};

        const std::size_t copied = std::min(output.size(), reply.output.size());
        if (copied != 0)
            std::memcpy(output.data(), reply.output.data(), copied);
        return IoResult{{}, reply.transferred.value_or(copied)};
    }
};

void TestAbiAndLimits()
{
    CHECK(Abi::kIoctlTorchGet == 0x222440u);
    CHECK(Abi::kIoctlTorchSet == 0x222444u);
    CHECK(Abi::kIoctlPenGet == 0x222448u);
    CHECK(sizeof(Abi::TorchStatusWire) == 32);
    CHECK(sizeof(Abi::TorchSetRequestWire) == 12);
    CHECK(sizeof(Abi::PenStatusWire) == 56);
    CHECK(offsetof(Abi::PenStatusWire, batteryPercent) == 12);
    CHECK(offsetof(Abi::PenStatusWire, penAddress) == 16);
    CHECK(offsetof(Abi::PenStatusWire, stage) == 48);
    CHECK(offsetof(Abi::PenStatusWire, chargeStatus) == 52);
    CHECK(kTorchMinimumMilliamps == 10);
    CHECK(kTorchStepMilliamps == 10);
    CHECK(kTorchMaximumMilliamps == 1000);
    CHECK(kTorchMaximumTimeoutSeconds == 3600);
}

void TestErrorMapping()
{
    CHECK(MakeWin32Error(ERROR_SUCCESS).ok());
    CHECK(HardwareErrorCodeName(HardwareErrorCode::None) == std::wstring(L"None"));
    CHECK(HardwareErrorCodeName(HardwareErrorCode::AccessDenied) == std::wstring(L"AccessDenied"));

    CHECK(MakeWin32Error(ERROR_FILE_NOT_FOUND).code == HardwareErrorCode::DeviceUnavailable);
    CHECK(MakeWin32Error(ERROR_PATH_NOT_FOUND).code == HardwareErrorCode::DeviceUnavailable);
    CHECK(MakeWin32Error(ERROR_NO_MORE_ITEMS).code == HardwareErrorCode::DeviceUnavailable);
    CHECK(MakeWin32Error(ERROR_INVALID_HANDLE).code == HardwareErrorCode::DeviceUnavailable);
    CHECK(MakeWin32Error(ERROR_NOT_READY).code == HardwareErrorCode::DriverNotReady);

    const HardwareError denied = MakeWin32Error(ERROR_ACCESS_DENIED);
    CHECK(denied.code == HardwareErrorCode::AccessDenied);
    CHECK(denied.win32Error == ERROR_ACCESS_DENIED);
    CHECK(!denied.ok());
    CHECK(static_cast<bool>(denied));

    CHECK(MakeWin32Error(ERROR_NOT_SUPPORTED).code == HardwareErrorCode::NotSupported);
    CHECK(MakeWin32Error(ERROR_INVALID_FUNCTION).code == HardwareErrorCode::NotSupported);
    CHECK(MakeWin32Error(ERROR_CALL_NOT_IMPLEMENTED).code == HardwareErrorCode::NotSupported);
    CHECK(MakeWin32Error(ERROR_INVALID_PARAMETER).code == HardwareErrorCode::InvalidArgument);
    CHECK(MakeWin32Error(ERROR_INVALID_DATA).code == HardwareErrorCode::InvalidData);
    CHECK(MakeWin32Error(ERROR_INSUFFICIENT_BUFFER).code == HardwareErrorCode::InvalidData);
    CHECK(MakeWin32Error(ERROR_GEN_FAILURE).code == HardwareErrorCode::DeviceFault);
#ifdef ERROR_DEVICE_HARDWARE_ERROR
    CHECK(MakeWin32Error(ERROR_DEVICE_HARDWARE_ERROR).code == HardwareErrorCode::DeviceFault);
#endif
    CHECK(MakeWin32Error(ERROR_IO_DEVICE).code == HardwareErrorCode::IoFailure);

    const std::wstring description = DescribeHardwareError(denied);
    CHECK(description.find(L"AccessDenied") != std::wstring::npos);
    CHECK(description.find(L"5") != std::wstring::npos);
    CHECK(DescribeHardwareError({}) == L"OK");
    CHECK(!DescribeHardwareError(MakeError(HardwareErrorCode::InvalidArgument)).empty());
}

void TestTorchDecode()
{
    FakeTransport transport;
    transport.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
    TorchBackend backend(transport);

    auto state = backend.Read();
    CHECK(state.ok());
    if (state)
    {
        CHECK(state->available);
        CHECK(!state->lit);
        CHECK(state->milliamps == 0);
        CHECK(state->maxMilliamps == 500);
        CHECK(state->remainingSeconds == 0);
        CHECK(state->faults == 0);
        CHECK(state->status1 == 0x11);
        CHECK(state->status2 == 0x22);
        CHECK(state->status3 == 0x33);
        CHECK(state->revision == 2);
        CHECK(state->channelEnabled == 0x03);
        CHECK(state->moduleEnabled == 0x80);
        CHECK(state->reserved == 0x1234);
        CHECK(state->canTurnOn());
        CHECK(!state->canAdjust());
    }
    CHECK(transport.calls.size() == 1);
    if (!transport.calls.empty())
    {
        CHECK(transport.calls[0].ioctl == Abi::kIoctlTorchGet);
        CHECK(!transport.calls[0].writeAccess);
        CHECK(transport.calls[0].input.empty());
        CHECK(transport.calls[0].outputSize == 32);
    }

    TorchState gate;
    gate.available = true;
    gate.maxMilliamps = 500;
    gate.lit = true;
    gate.faults = 0;
    CHECK(gate.canTurnOn());
    CHECK(gate.canAdjust());
    gate.faults = static_cast<std::uint32_t>(TorchFault::Thermal);
    CHECK(!gate.canTurnOn());
    CHECK(!gate.canAdjust());
    CHECK(HasTorchFault(gate.faults, TorchFault::Thermal));
    CHECK(!HasTorchFault(gate.faults, TorchFault::Short));
    gate.faults = static_cast<std::uint32_t>(TorchFault::Short) | static_cast<std::uint32_t>(TorchFault::Voltage);
    CHECK(HasTorchFault(gate.faults, TorchFault::Short));
    CHECK(HasTorchFault(gate.faults, TorchFault::Voltage));
    gate.faults = 0;
    gate.maxMilliamps = kTorchMinimumMilliamps - 1;
    CHECK(!gate.canTurnOn());
    gate.maxMilliamps = kTorchMinimumMilliamps;
    CHECK(gate.canTurnOn());
    gate.available = false;
    CHECK(!gate.canTurnOn());

    FakeTransport shortTransport;
    auto shortBytes = TorchBytes(1, 0, 0, 500, 0, 0);
    shortBytes.resize(16);
    shortTransport.replies.push_back(OkReply(shortBytes));
    TorchBackend shortBackend(shortTransport);
    auto shortState = shortBackend.Read();
    CHECK(!shortState.ok());
    CHECK(shortState.error.code == HardwareErrorCode::InvalidData);

    FakeTransport truncatedTransport;
    FakeReply truncated = OkReply(TorchBytes(1, 0, 0, 500, 0, 0));
    truncated.transferred = 16;
    truncatedTransport.replies.push_back(std::move(truncated));
    TorchBackend truncatedBackend(truncatedTransport);
    CHECK(!truncatedBackend.Read().ok());

    FakeTransport deniedTransport;
    deniedTransport.replies.push_back(ErrorReply(HardwareErrorCode::AccessDenied, ERROR_ACCESS_DENIED));
    TorchBackend deniedBackend(deniedTransport);
    auto denied = deniedBackend.Read();
    CHECK(!denied.ok());
    CHECK(denied.error.code == HardwareErrorCode::AccessDenied);
    CHECK(denied.error.win32Error == ERROR_ACCESS_DENIED);
}

void TestTorchSet()
{
    // Successful on + brightness + timeout.
    {
        FakeTransport transport;
        transport.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        transport.replies.push_back(OkReply(TorchBytes(1, 1, 250, 500, 60, 0)));
        TorchBackend backend(transport);

        auto result = backend.Set(TorchSetRequest{true, 250, 60});
        CHECK(result.ok());
        if (result)
        {
            CHECK(result->lit);
            CHECK(result->milliamps == 250);
            CHECK(result->remainingSeconds == 60);
        }
        CHECK(transport.calls.size() == 2);
        if (transport.calls.size() == 2)
        {
            CHECK(transport.calls[0].ioctl == Abi::kIoctlTorchGet);
            CHECK(!transport.calls[0].writeAccess);
            CHECK(transport.calls[1].ioctl == Abi::kIoctlTorchSet);
            CHECK(transport.calls[1].writeAccess);
            CHECK(transport.calls[1].outputSize == 32);
            CHECK(transport.calls[1].input.size() == sizeof(Abi::TorchSetRequestWire));
            Abi::TorchSetRequestWire wire{};
            if (transport.calls[1].input.size() == sizeof(wire))
            {
                std::memcpy(&wire, transport.calls[1].input.data(), sizeof(wire));
                CHECK(wire.mode == 1);
                CHECK(wire.milliamps == 250);
                CHECK(wire.timeoutSeconds == 60);
            }
        }
    }

    {
        FakeTransport transport;
        transport.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        TorchBackend backend(transport);
        const auto result = backend.Set(TorchSetRequest{true, 75, 0, true});
        CHECK(result && !result->lit);
        CHECK(transport.calls.size() == 1);
    }
    {
        FakeTransport transport;
        transport.replies.push_back(OkReply(TorchBytes(1, 1, 75, 500, 0, 0)));
        TorchBackend backend(transport);
        const auto result = backend.Set(TorchSetRequest{true, 75, 0, true});
        CHECK(result && result->lit && result->milliamps == 75);
        CHECK(transport.calls.size() == 1);
    }
    {
        FakeTransport transport;
        transport.replies.push_back(OkReply(TorchBytes(1, 1, 75, 500, 0, 0)));
        transport.replies.push_back(OkReply(TorchBytes(1, 1, 100, 500, 0, 0)));
        TorchBackend backend(transport);
        const auto result = backend.Set(TorchSetRequest{true, 100, 0, true});
        CHECK(result && result->lit && result->milliamps == 100);
        CHECK(transport.calls.size() == 2);
    }

    // 0 mA means the driver default / reported maximum.
    {
        FakeTransport transport;
        transport.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        transport.replies.push_back(OkReply(TorchBytes(1, 1, 500, 500, 0, 0)));
        TorchBackend backend(transport);
        CHECK(backend.Set(TorchSetRequest{true, 0, 0}).ok());
        CHECK(transport.calls.size() == 2);
        if (transport.calls.size() == 2)
        {
            Abi::TorchSetRequestWire wire{};
            std::memcpy(&wire, transport.calls[1].input.data(), sizeof(wire));
            CHECK(wire.mode == 1);
            CHECK(wire.milliamps == 500);
            CHECK(wire.timeoutSeconds == 0);
        }
    }

    // Request validation happens before any I/O.
    {
        FakeTransport transport;
        TorchBackend backend(transport);
        CHECK(!backend.Set(TorchSetRequest{true, 250, 3601}).ok());
        CHECK(backend.Set(TorchSetRequest{true, 250, 3601}).error.code == HardwareErrorCode::InvalidArgument);
        CHECK(transport.calls.empty());
    }

    // Below minimum, above maximum, and timeout at the boundary.
    {
        FakeTransport low;
        low.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        TorchBackend lowBackend(low);
        auto lowResult = lowBackend.Set(TorchSetRequest{true, 9, 0});
        CHECK(!lowResult.ok());
        CHECK(lowResult.error.code == HardwareErrorCode::InvalidArgument);
        CHECK(low.calls.size() == 1);  // Read only; no write.
    }
    {
        FakeTransport high;
        high.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        TorchBackend highBackend(high);
        auto highResult = highBackend.Set(TorchSetRequest{true, 501, 0});
        CHECK(!highResult.ok());
        CHECK(highResult.error.code == HardwareErrorCode::InvalidArgument);
        CHECK(high.calls.size() == 1);
    }
    {
        FakeTransport capped;
        capped.replies.push_back(OkReply(TorchBytes(1, 0, 0, 2000, 0, 0)));
        capped.replies.push_back(OkReply(TorchBytes(1, 1, 1000, 2000, 0, 0)));
        TorchBackend cappedBackend(capped);
        CHECK(cappedBackend.Set(TorchSetRequest{true, 1500, 0}).error.code == HardwareErrorCode::InvalidArgument);
        CHECK(capped.calls.size() == 1);

        FakeTransport cappedDefault;
        cappedDefault.replies.push_back(OkReply(TorchBytes(1, 0, 0, 2000, 0, 0)));
        cappedDefault.replies.push_back(OkReply(TorchBytes(1, 1, 1000, 2000, 0, 0)));
        TorchBackend cappedDefaultBackend(cappedDefault);
        CHECK(cappedDefaultBackend.Set(TorchSetRequest{true, 0, 0}).ok());
        if (cappedDefault.calls.size() == 2)
        {
            Abi::TorchSetRequestWire wire{};
            std::memcpy(&wire, cappedDefault.calls[1].input.data(), sizeof(wire));
            CHECK(wire.milliamps == 1000);
        }
    }
    {
        FakeTransport boundary;
        boundary.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        boundary.replies.push_back(OkReply(TorchBytes(1, 1, 250, 500, 3600, 0)));
        TorchBackend backend(boundary);
        CHECK(backend.Set(TorchSetRequest{true, 250, 3600}).ok());
    }

    // Faulted/unsupported torch: on is refused, off is still allowed.
    {
        FakeTransport faulted;
        faulted.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 1)));
        TorchBackend backend(faulted);
        auto result = backend.Set(TorchSetRequest{true, 250, 0});
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::DeviceFault);
        CHECK(faulted.calls.size() == 1);
    }
    {
        FakeTransport unavailable;
        unavailable.replies.push_back(OkReply(TorchBytes(0, 0, 0, 500, 0, 0)));
        TorchBackend backend(unavailable);
        auto result = backend.Set(TorchSetRequest{true, 250, 0});
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::NotSupported);
        CHECK(unavailable.calls.size() == 1);
    }
    {
        FakeTransport faultedOff;
        faultedOff.replies.push_back(OkReply(TorchBytes(1, 1, 250, 500, 0, 16)));
        faultedOff.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 16)));
        TorchBackend backend(faultedOff);
        auto result = backend.Set(TorchSetRequest{false, 9999, 123});
        CHECK(result.ok());
        if (result)
            CHECK(!result->lit);
        CHECK(faultedOff.calls.size() == 2);
        if (faultedOff.calls.size() == 2)
        {
            Abi::TorchSetRequestWire wire{};
            std::memcpy(&wire, faultedOff.calls[1].input.data(), sizeof(wire));
            CHECK(wire.mode == 0);
            CHECK(wire.milliamps == 0);
            CHECK(wire.timeoutSeconds == 0);
        }
    }
    {
        FakeTransport unavailableOff;
        unavailableOff.replies.push_back(OkReply(TorchBytes(0, 0, 0, 0, 0, 0)));
        TorchBackend backend(unavailableOff);
        CHECK(backend.Set(TorchSetRequest{false, 0, 0}).error.code == HardwareErrorCode::NotSupported);
        CHECK(unavailableOff.calls.size() == 1);
    }

    // Read errors propagate before a write.
    {
        FakeTransport denied;
        denied.replies.push_back(ErrorReply(HardwareErrorCode::AccessDenied, ERROR_ACCESS_DENIED));
        TorchBackend backend(denied);
        auto result = backend.Set(TorchSetRequest{true, 250, 0});
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::AccessDenied);
        CHECK(denied.calls.size() == 1);
    }

    // Write failure is not retried.
    {
        FakeTransport failedWrite;
        failedWrite.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        failedWrite.replies.push_back(ErrorReply(HardwareErrorCode::DeviceFault, ERROR_GEN_FAILURE));
        TorchBackend backend(failedWrite);
        auto result = backend.Set(TorchSetRequest{true, 250, 0});
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::DeviceFault);
        CHECK(failedWrite.calls.size() == 2);
    }

    // A successful write with a short/truncated status response is reported as
    // InvalidData; the caller must re-read to reconcile hardware state.
    {
        FakeTransport shortWrite;
        shortWrite.replies.push_back(OkReply(TorchBytes(1, 0, 0, 500, 0, 0)));
        auto shortBytes = TorchBytes(1, 1, 250, 500, 0, 0);
        shortBytes.resize(20);
        shortWrite.replies.push_back(OkReply(shortBytes));
        TorchBackend backend(shortWrite);
        auto result = backend.Set(TorchSetRequest{true, 250, 0});
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::InvalidData);
        CHECK(shortWrite.calls.size() == 2);
    }
}

void TestTorchPercentMapping()
{
    TorchState status;
    status.available = true;
    status.maxMilliamps = 500;
    CHECK(TorchMilliampsForPercent(status, 10) == 50);
    CHECK(TorchMilliampsForPercent(status, 11) == 55);
    CHECK(TorchMilliampsForPercent(status, 50) == 250);
    CHECK(TorchMilliampsForPercent(status, 100) == 500);
    CHECK(TorchMilliampsForPercent(status, 150) == 500);
    CHECK(TorchMilliampsForPercent(status, 0) == 10);
    CHECK(TorchMilliampsForPercent(status, -1) == 0);

    status.maxMilliamps = 30;
    CHECK(TorchMilliampsForPercent(status, 10) == 10);
    CHECK(TorchMilliampsForPercent(status, 100) == 30);

    status.maxMilliamps = 15;
    CHECK(TorchMilliampsForPercent(status, 100) == 15);

    status.maxMilliamps = 2000;
    CHECK(TorchMilliampsForPercent(status, 50) == 500);
    CHECK(TorchMilliampsForPercent(status, 100) == 1000);

    status.faults = 1;
    CHECK(TorchMilliampsForPercent(status, 50) == 0);
    status.faults = 0;
    status.available = false;
    CHECK(TorchMilliampsForPercent(status, 50) == 0);

    status.available = true;
    status.lit = true;
    CHECK(status.canAdjust());
    status.lit = false;
    CHECK(!status.canAdjust());
}

void TestPenDecode()
{
    FakeTransport transport;
    transport.replies.push_back(OkReply(PenBytes(77)));
    PenBackend backend(transport);
    auto state = backend.Read();
    CHECK(state.ok());
    if (state)
    {
        CHECK(state->ready);
        CHECK(state->docked);
        CHECK(state->batteryPercent.has_value());
        CHECK(state->batteryPercent.value_or(-1) == 77);
        CHECK(state->stage == 3);
        CHECK(state->chargeStatus == 2);
        CHECK(state->chipId == 0x1234);
        CHECK(state->firmwareVersion == 0x0102);
        CHECK(state->txVoltageMillivolts == 5000);
        CHECK(state->txCurrentMilliamps == 100);
        CHECK(state->hboostCode == 7);
        CHECK(state->hboostReturn == 8);
        CHECK(state->i2cErrors == 9);
        CHECK(state->irqCount == 10);
    }
    CHECK(transport.calls.size() == 1);
    if (!transport.calls.empty())
    {
        CHECK(transport.calls[0].ioctl == Abi::kIoctlPenGet);
        CHECK(!transport.calls[0].writeAccess);
        CHECK(transport.calls[0].input.empty());
        CHECK(transport.calls[0].outputSize == 56);
    }

    FakeTransport boundaries;
    boundaries.replies.push_back(OkReply(PenBytes(-1)));
    boundaries.replies.push_back(OkReply(PenBytes(0)));
    boundaries.replies.push_back(OkReply(PenBytes(100)));
    boundaries.replies.push_back(OkReply(PenBytes(101)));
    PenBackend boundaryBackend(boundaries);
    auto unknown = boundaryBackend.Read();
    CHECK(unknown.ok());
    if (unknown)
        CHECK(!unknown->batteryPercent.has_value());
    auto zero = boundaryBackend.Read();
    CHECK(zero.ok());
    if (zero)
        CHECK(zero->batteryPercent.value_or(-1) == 0);
    auto full = boundaryBackend.Read();
    CHECK(full.ok());
    if (full)
        CHECK(full->batteryPercent.value_or(-1) == 100);
    auto tooHigh = boundaryBackend.Read();
    CHECK(tooHigh.ok());
    if (tooHigh)
        CHECK(!tooHigh->batteryPercent.has_value());

    // Not ready / not present is still a successful read with explicit flags.
    {
        Abi::PenStatusWire raw{};
        raw.ready = 0;
        raw.present = 0;
        raw.batteryPercent = 55;
        FakeTransport notReady;
        notReady.replies.push_back(OkReply(BytesOf(raw)));
        PenBackend notReadyBackend(notReady);
        auto result = notReadyBackend.Read();
        CHECK(result.ok());
        if (result)
        {
            CHECK(!result->ready);
            CHECK(!result->docked);
            CHECK(result->batteryPercent.value_or(-1) == 55);
        }
    }

    {
        auto bytes = PenBytes(50);
        bytes.resize(40);
        FakeTransport shortTransport;
        shortTransport.replies.push_back(OkReply(bytes));
        PenBackend shortBackend(shortTransport);
        auto result = shortBackend.Read();
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::InvalidData);
    }
    {
        FakeReply truncated = OkReply(PenBytes(50));
        truncated.transferred = 32;
        FakeTransport truncatedTransport;
        truncatedTransport.replies.push_back(std::move(truncated));
        PenBackend truncatedBackend(truncatedTransport);
        CHECK(truncatedBackend.Read().error.code == HardwareErrorCode::InvalidData);
    }
    {
        FakeTransport unsupported;
        unsupported.replies.push_back(ErrorReply(HardwareErrorCode::NotSupported, ERROR_NOT_SUPPORTED));
        PenBackend unsupportedBackend(unsupported);
        auto result = unsupportedBackend.Read();
        CHECK(!result.ok());
        CHECK(result.error.code == HardwareErrorCode::NotSupported);
        CHECK(result.error.win32Error == ERROR_NOT_SUPPORTED);
    }
}

std::vector<std::byte> SummaryBytes(std::uint32_t version, std::uint32_t state, std::size_t size = 8)
{
    std::vector<std::byte> bytes(size, std::byte{0xAA});
    for (std::size_t i = 0; i < 4 && i < size; ++i)
    {
        bytes[i] = static_cast<std::byte>((version >> (i * 8)) & 0xFFu);
        if (4 + i < size)
            bytes[4 + i] = static_cast<std::byte>((state >> (i * 8)) & 0xFFu);
    }
    return bytes;
}

void TestKeyboardParse()
{
    {
        const auto bytes = SummaryBytes(1, 3);
        const auto parsed = ParsePogoSummary(bytes);
        CHECK(parsed.error.ok());
        CHECK(parsed.state.summaryAvailable);
        CHECK(parsed.state.summaryVersion == 1);
        CHECK(parsed.state.rawState == 3);
        CHECK(parsed.state.connected.has_value());
        CHECK(parsed.state.connected.value_or(false));
    }
    for (const std::uint32_t disconnected : {1u, 2u, 4u})
    {
        const auto parsed = ParsePogoSummary(SummaryBytes(1, disconnected));
        CHECK(parsed.error.ok());
        CHECK(parsed.state.summaryAvailable);
        CHECK(parsed.state.connected.has_value());
        CHECK(!parsed.state.connected.value_or(true));
    }
    for (const std::uint32_t unknown : {0u, 5u, 6u, 0xFFFFFFFFu})
    {
        const auto parsed = ParsePogoSummary(SummaryBytes(1, unknown));
        CHECK(parsed.error.ok());
        CHECK(parsed.state.summaryAvailable);
        CHECK(!parsed.state.connected.has_value());
        CHECK(parsed.state.rawState == unknown);
    }
    {
        const auto parsed = ParsePogoSummary(SummaryBytes(2, 3));
        CHECK(parsed.error.code == HardwareErrorCode::InvalidData);
        CHECK(!parsed.state.summaryAvailable);
        CHECK(parsed.state.summaryVersion == 2);
        CHECK(!parsed.state.connected.has_value());
    }
    {
        const auto parsed = ParsePogoSummary(SummaryBytes(1, 3, 7));
        CHECK(parsed.error.code == HardwareErrorCode::InvalidData);
        CHECK(!parsed.state.summaryAvailable);
        CHECK(!parsed.state.connected.has_value());
    }
    {
        const auto parsed = ParsePogoSummary(SummaryBytes(1, 3, 64));
        CHECK(parsed.error.ok());
        CHECK(parsed.state.connected.value_or(false));
    }
    {
        const auto parsed = ParsePogoSummary({});
        CHECK(parsed.error.code == HardwareErrorCode::InvalidData);
        CHECK(!parsed.state.summaryAvailable);
    }
}

constexpr std::uint32_t kPowerOnLine = 0x1u;
constexpr std::uint32_t kPowerDischarging = 0x2u;
constexpr std::uint32_t kPowerCharging = 0x4u;

BatteryProbeRaw FullProbe()
{
    BatteryProbeRaw probe;
    probe.deviceFound = true;
    probe.powerState = kPowerOnLine | kPowerCharging;
    probe.capacityMilliwattHours = 12345;
    probe.voltageMillivolts = 3910;
    probe.rateMilliwatts = 12345;
    probe.designedCapacityMilliwattHours = 20000;
    probe.fullChargedCapacityMilliwattHours = 19000;
    probe.cycleCount = 42;
    probe.temperatureDeciKelvin = 2982;  // 25.05 C with the C# formula.
    return probe;
}

void TestBatteryCompose()
{
    // Charging summary + complete telemetry/details.
    {
        BatterySummaryRaw summary{1, 0x08, 73};
        const BatteryProbeRaw probe = FullProbe();
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.present);
        CHECK(state.percent.has_value());
        CHECK(state.percent.value_or(-1) == 73);
        CHECK(state.powerLine == PowerLine::Online);
        CHECK(state.charging);
        CHECK(!state.discharging);
        CHECK(state.watts.has_value());
        CHECK(Near(state.watts.value_or(0), 12.345));
        CHECK(state.details.has_value());
        CHECK(state.detailError.ok());
        if (state.details)
        {
            CHECK(state.details->voltageVolts.has_value());
            CHECK(Near(state.details->voltageVolts.value_or(0), 3.91));
            CHECK(state.details->temperatureCelsius.has_value());
            CHECK(Near(state.details->temperatureCelsius.value_or(0), 25.05));
            CHECK(state.details->cycleCount.value_or(999) == 42);
            CHECK(Near(state.details->remainingWh.value_or(0), 12.345));
            CHECK(Near(state.details->fullWh.value_or(0), 19.0));
            CHECK(Near(state.details->designWh.value_or(0), 20.0));
        }

        // includeDetails=false keeps summary/watts but omits the details block.
        const BatteryState summaryOnly = ComposeBatteryState(summary, probe, false);
        CHECK(summaryOnly.watts.has_value());
        CHECK(!summaryOnly.details.has_value());
        CHECK(summaryOnly.detailError.ok());
    }

    // Discharging: negative watts, offline line, discharging flag.
    {
        BatterySummaryRaw summary{0, 0x00, 50};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerDischarging;
        probe.rateMilliwatts = -8000;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.present);
        CHECK(state.powerLine == PowerLine::Offline);
        CHECK(!state.charging);
        CHECK(state.discharging);
        CHECK(state.watts.has_value());
        CHECK(Near(state.watts.value_or(0), -8.0));
    }

    // Idle/AC: zero watts should not become -0.0.
    {
        BatterySummaryRaw summary{1, 0x00, 90};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerOnLine;
        probe.rateMilliwatts = 0;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(!state.charging);
        CHECK(!state.discharging);
        CHECK(state.watts.has_value());
        CHECK(state.watts.value_or(-1) == 0.0);
        CHECK(std::signbit(state.watts.value_or(-1)) == false);
    }

    // Unknown rate -> no watts, even with details available.
    {
        BatterySummaryRaw summary{0, 0x00, 40};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerDischarging;
        probe.rateMilliwatts = std::numeric_limits<std::int32_t>::min();
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.details.has_value());
        CHECK(!state.watts.has_value());
        CHECK(state.detailError.ok());
    }

    // Some battery drivers use -1 (0xFFFFFFFF) for an invalid Rate instead of
    // the SDK's BATTERY_UNKNOWN_RATE. It must also stay unknown.
    {
        BatterySummaryRaw summary{0, 0x00, 40};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerDischarging;
        probe.rateMilliwatts = -1;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(!state.watts.has_value());
        CHECK(state.details.has_value());
    }

    // Summary-only fallback without a battery device.
    {
        BatterySummaryRaw summary{0, 0x00, 80};
        BatteryProbeRaw probe;
        probe.error = MakeError(HardwareErrorCode::DeviceUnavailable);
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.present);
        CHECK(state.percent.value_or(-1) == 80);
        CHECK(state.discharging);  // Inferred from offline line + present + not charging.
        CHECK(!state.watts.has_value());
        CHECK(!state.details.has_value());
        CHECK(state.detailError.code == HardwareErrorCode::DeviceUnavailable);
    }

    // No battery at all: AC-only/unknown summary.
    {
        BatterySummaryRaw summary{1, 0x80, 255};
        BatteryProbeRaw probe;
        probe.error = MakeError(HardwareErrorCode::DeviceUnavailable);
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(!state.present);
        CHECK(!state.percent.has_value());
        CHECK(state.powerLine == PowerLine::Online);
        CHECK(!state.charging);
        CHECK(!state.discharging);
        CHECK(!state.watts.has_value());
        CHECK(!state.details.has_value());
        CHECK(state.detailError.code == HardwareErrorCode::DeviceUnavailable);
    }

    // No-battery flag suppresses the percentage even when the byte looks valid,
    // matching the C# `(BatteryFlag & 128) == 0` rule.
    {
        BatterySummaryRaw summary{1, 0x80, 100};
        BatteryProbeRaw probe;
        probe.error = MakeError(HardwareErrorCode::DeviceUnavailable);
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(!state.present);
        CHECK(!state.percent.has_value());
        CHECK(!state.details.has_value());
    }

    // Unknown summary bytes but a valid battery device: device implies present.
    {
        BatterySummaryRaw summary{255, 255, 255};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerDischarging;
        probe.rateMilliwatts = -1000;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.present);
        CHECK(!state.percent.has_value());
        CHECK(state.powerLine == PowerLine::Unknown);
        CHECK(state.discharging);
        CHECK(Near(state.watts.value_or(0), -1.0));
    }

    // The charging label follows SYSTEM_POWER_STATUS (as in C#). If only the
    // battery PowerState says charging, the raw state still gives watts a
    // positive sign, but the label is not overridden.
    {
        BatterySummaryRaw summary{255, 255, 255};
        BatteryProbeRaw probe = FullProbe();
        probe.powerState = kPowerOnLine | kPowerCharging;
        probe.rateMilliwatts = 5000;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(!state.charging);
        CHECK(!state.discharging);
        CHECK(state.watts.has_value());
        CHECK(Near(state.watts.value_or(0), 5.0));
    }

    // Device found, but reading its information block failed: partial details
    // are still useful and the error is exposed.
    {
        BatterySummaryRaw summary{1, 0x08, 60};
        BatteryProbeRaw probe = FullProbe();
        probe.error = MakeError(HardwareErrorCode::InvalidData);
        probe.designedCapacityMilliwattHours.reset();
        probe.fullChargedCapacityMilliwattHours.reset();
        probe.cycleCount.reset();
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.details.has_value());
        CHECK(state.detailError.code == HardwareErrorCode::InvalidData);
        if (state.details)
        {
            CHECK(state.details->voltageVolts.has_value());
            CHECK(!state.details->cycleCount.has_value());
            CHECK(!state.details->fullWh.has_value());
        }
    }

    // Relative-capacity batteries must not be presented as Wh.
    {
        BatterySummaryRaw summary{1, 0x08, 70};
        BatteryProbeRaw probe = FullProbe();
        probe.capacityRelative = true;
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.details.has_value());
        if (state.details)
        {
            CHECK(!state.details->remainingWh.has_value());
            CHECK(!state.details->fullWh.has_value());
            CHECK(!state.details->designWh.has_value());
            CHECK(state.details->voltageVolts.has_value());
            CHECK(state.details->temperatureCelsius.has_value());
            CHECK(state.details->cycleCount.has_value());
        }
    }

    // Optional telemetry values outside the expected range stay unknown.
    {
        BatterySummaryRaw summary{1, 0x08, 70};
        BatteryProbeRaw probe = FullProbe();
        probe.voltageMillivolts = 0;
        probe.temperatureDeciKelvin = 1999;
        probe.fullChargedCapacityMilliwattHours = 0;
        probe.designedCapacityMilliwattHours = 0;
        probe.capacityMilliwattHours.reset();
        probe.cycleCount.reset();
        const BatteryState state = ComposeBatteryState(summary, probe, true);
        CHECK(state.details.has_value());
        if (state.details)
        {
            CHECK(!state.details->voltageVolts.has_value());
            CHECK(!state.details->temperatureCelsius.has_value());
            CHECK(!state.details->remainingWh.has_value());
            CHECK(!state.details->fullWh.has_value());
            CHECK(!state.details->designWh.has_value());
            CHECK(!state.details->cycleCount.has_value());
        }
        probe.temperatureDeciKelvin = 4001;
        const BatteryState hot = ComposeBatteryState(summary, probe, true);
        CHECK(hot.details.has_value());
        if (hot.details)
            CHECK(!hot.details->temperatureCelsius.has_value());
    }
}

void TestCpuAndRateMath()
{
    CpuTimesRaw previous{100, 200, 100, 1000};
    CpuTimesRaw current{150, 300, 200, 2000};
    auto usage = ComputeCpuUsage(previous, current);
    CHECK(usage.has_value());
    if (usage)
    {
        CHECK(Near(usage->usagePercent, 75.0));
        CHECK(Near(usage->userPercent, 50.0));
        CHECK(Near(usage->kernelPercent, 25.0));
    }

    CHECK(!ComputeCpuUsage(current, current).has_value());
    {
        CpuTimesRaw later = current;
        later.timestampMs = 1000 + 8001;
        CHECK(!ComputeCpuUsage(previous, later).has_value());
        later.timestampMs = 1000 + 8000;
        CHECK(ComputeCpuUsage(previous, later).has_value());
        later.timestampMs = 1000 + 8000;
        later.user = 99;
        CHECK(!ComputeCpuUsage(previous, later).has_value());
        later = current;
        later.idle = 50;
        CHECK(!ComputeCpuUsage(previous, later).has_value());
    }
    {
        // No idle/kernel/user delta available.
        CpuTimesRaw sameCounters = previous;
        sameCounters.timestampMs = 2000;
        CHECK(!ComputeCpuUsage(previous, sameCounters).has_value());
    }
    {
        // Idle delta greater than kernel delta is anomalous; kernel busy clamps to 0.
        CpuTimesRaw oddPrevious{100, 100, 100, 1000};
        CpuTimesRaw oddCurrent{200, 100, 200, 2000};
        auto odd = ComputeCpuUsage(oddPrevious, oddCurrent);
        CHECK(odd.has_value());
        if (odd)
        {
            CHECK(Near(odd->kernelPercent, 0.0));
            CHECK(Near(odd->userPercent, 100.0));
            CHECK(Near(odd->usagePercent, 100.0));
        }
    }

    CHECK(ComputeByteRate(1000, 2000, 1000).has_value());
    CHECK(Near(ComputeByteRate(1000, 2000, 1000).value_or(-1), 1000.0));
    CHECK(Near(ComputeByteRate(1000, 2000, 2000).value_or(-1), 500.0));
    CHECK(Near(ComputeByteRate(0, 0, 1000).value_or(-1), 0.0));
    CHECK(!ComputeByteRate(1000, 2000, 0).has_value());
    CHECK(!ComputeByteRate(1000, 2000, 8001).has_value());
    CHECK(ComputeByteRate(1000, 2000, 8000).has_value());
    CHECK(!ComputeByteRate(2000, 1000, 1000).has_value());
}

void PrintBattery(const Result<BatteryState>& result)
{
    std::wostringstream out;
    if (!result)
    {
        out << L"  battery: error " << DescribeHardwareError(result.error);
        PrintWide(out.str());
        return;
    }
    const BatteryState& state = *result;
    out << L"  battery: present=" << state.present << L" percent=";
    if (state.percent)
        out << *state.percent;
    else
        out << L"unknown";
    out << L" charging=" << state.charging << L" discharging=" << state.discharging << L" watts=";
    if (state.watts)
        out << *state.watts;
    else
        out << L"unknown";
    out << L" details=" << state.details.has_value() << L" detailError="
        << DescribeHardwareError(state.detailError);
    if (state.details)
    {
        const BatteryDetails& details = *state.details;
        out << L"\n    voltage="
            << (details.voltageVolts ? std::to_wstring(*details.voltageVolts) : L"unknown") << L" tempC="
            << (details.temperatureCelsius ? std::to_wstring(*details.temperatureCelsius) : L"unknown")
            << L" cycles=" << (details.cycleCount ? std::to_wstring(*details.cycleCount) : L"unknown")
            << L" remainingWh="
            << (details.remainingWh ? std::to_wstring(*details.remainingWh) : L"unknown") << L" fullWh="
            << (details.fullWh ? std::to_wstring(*details.fullWh) : L"unknown") << L" designWh="
            << (details.designWh ? std::to_wstring(*details.designWh) : L"unknown");
    }
    PrintWide(out.str());
}

void TestLiveReadOnlySmoke(bool strictBattery)
{
    PrintWide(L"[live] read-only smoke on this machine (no torch write)");
    ErhaiHardware hardware;

    const auto battery = hardware.ReadBattery(true);
    PrintBattery(battery);
    if (strictBattery)
        CHECK(battery.ok());
    if (battery)
    {
        if (battery->percent)
            CHECK(*battery->percent >= 0 && *battery->percent <= 100);
        if (battery->details && battery->details->temperatureCelsius)
            CHECK(*battery->details->temperatureCelsius > -100.0 && *battery->details->temperatureCelsius < 200.0);
        if (battery->details && battery->details->voltageVolts)
            CHECK(*battery->details->voltageVolts > 0.0 && *battery->details->voltageVolts < 100.0);
    }

    const auto torch = hardware.ReadTorch();
    if (torch)
    {
        std::wostringstream out;
        out << L"  torch: ok available=" << torch->available << L" lit=" << torch->lit
            << L" mA=" << torch->milliamps << L" max=" << torch->maxMilliamps << L" faults=" << torch->faults;
        PrintWide(out.str());
        if (torch->available)
            CHECK(torch->maxMilliamps >= kTorchMinimumMilliamps);
        CHECK(torch->lit || torch->milliamps == 0);
    }
    else
    {
        PrintWide(L"  torch: " + DescribeHardwareError(torch.error));
    }

    const auto pen = hardware.ReadPen();
    if (pen)
    {
        std::wostringstream out;
        out << L"  pen: ok ready=" << pen->ready << L" docked=" << pen->docked << L" soc=";
        if (pen->batteryPercent)
            out << *pen->batteryPercent;
        else
            out << L"unknown";
        out << L" stage=" << pen->stage << L" charge=" << pen->chargeStatus;
        PrintWide(out.str());
        if (pen->batteryPercent)
            CHECK(*pen->batteryPercent >= 0 && *pen->batteryPercent <= 100);
    }
    else
    {
        PrintWide(L"  pen: " + DescribeHardwareError(pen.error));
    }

    const auto keyboard = hardware.ReadKeyboard();
    if (keyboard)
    {
        std::wostringstream out;
        out << L"  keyboard: ok available=" << keyboard->summaryAvailable << L" connected=";
        if (keyboard->connected)
            out << (*keyboard->connected ? L"true" : L"false");
        else
            out << L"unknown";
        out << L" version=" << keyboard->summaryVersion << L" raw=" << keyboard->rawState;
        PrintWide(out.str());
        if (keyboard->summaryAvailable)
            CHECK(keyboard->summaryVersion == 1);
    }
    else
    {
        PrintWide(L"  keyboard: " + DescribeHardwareError(keyboard.error));
    }

    // Per-instance 1s sampling: the first call has memory but no CPU/network
    // rate yet; the second call (about 1.1s later) should have CPU usage.
    ErhaiHardware monitor;
    const auto first = monitor.ReadSystemMetrics();
    CHECK(first.ok());
    if (first)
    {
        CHECK(first->memory.has_value());
        if (first->memory)
        {
            CHECK(first->memory->totalBytes > 0);
            CHECK(first->memory->usedBytes <= first->memory->totalBytes);
            CHECK(first->memory->usagePercent >= 0.0 && first->memory->usagePercent <= 100.0);
        }
        CHECK(!first->cpu.has_value());
        if (first->network)
            CHECK(!first->network->downloadBytesPerSecond.has_value() || first->network->downloadBytesPerSecond.value() >= 0.0);
        std::wostringstream out;
        out << L"  metrics[1]: memory=" << first->memory.has_value() << L" cpu=" << first->cpu.has_value()
            << L" network=" << first->network.has_value();
        PrintWide(out.str());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    const auto second = monitor.ReadSystemMetrics();
    CHECK(second.ok());
    if (second)
    {
        CHECK(second->memory.has_value());
        CHECK(second->cpu.has_value());
        if (second->cpu)
        {
            CHECK(second->cpu->usagePercent >= 0.0 && second->cpu->usagePercent <= 100.0);
            CHECK(second->cpu->userPercent >= 0.0 && second->cpu->userPercent <= 100.0);
            CHECK(second->cpu->kernelPercent >= 0.0 && second->cpu->kernelPercent <= 100.0);
            CHECK(second->cpu->logicalProcessors > 0);
        }
        if (second->network)
        {
            CHECK(second->network->downloadBytesPerSecond.has_value());
            CHECK(second->network->uploadBytesPerSecond.has_value());
            if (second->network->downloadBytesPerSecond)
                CHECK(*second->network->downloadBytesPerSecond >= 0.0);
            if (second->network->uploadBytesPerSecond)
                CHECK(*second->network->uploadBytesPerSecond >= 0.0);
        }
        std::wostringstream out;
        out << L"  metrics[2]: cpu=";
        if (second->cpu)
            out << second->cpu->usagePercent << L"% (" << second->cpu->logicalProcessors << L" logical)";
        else
            out << L"unknown";
        if (second->network)
        {
            out << L" network=" << second->network->name << L" down=";
            if (second->network->downloadBytesPerSecond)
                out << *second->network->downloadBytesPerSecond << L" B/s";
            else
                out << L"unknown";
            out << L" up=";
            if (second->network->uploadBytesPerSecond)
                out << *second->network->uploadBytesPerSecond << L" B/s";
            else
                out << L"unknown";
        }
        else
        {
            out << L" network=unavailable";
        }
        PrintWide(out.str());
    }

    // Also exercise a clean close/reopen sequence (device handles are per call).
    ErhaiHardware secondInstance;
    const auto third = secondInstance.ReadSystemMetrics();
    CHECK(third.ok());
    if (third)
        CHECK(!third->cpu.has_value());
}
}  // namespace

int main(int argc, char** argv)
{
    bool skipLive = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--skip-live")
            skipLive = true;
    }

    using TestFunction = void (*)();
    struct TestCase
    {
        const char* name;
        TestFunction function;
    };
    const TestCase cases[] = {
        {"AbiAndLimits", TestAbiAndLimits},
        {"ErrorMapping", TestErrorMapping},
        {"TorchDecode", TestTorchDecode},
        {"TorchSet", TestTorchSet},
        {"TorchPercentMapping", TestTorchPercentMapping},
        {"PenDecode", TestPenDecode},
        {"KeyboardParse", TestKeyboardParse},
        {"BatteryCompose", TestBatteryCompose},
        {"CpuAndRateMath", TestCpuAndRateMath},
    };

    for (const TestCase& test : cases)
    {
        const int before = g_failures;
        try
        {
            test.function();
        }
        catch (const std::exception& error)
        {
            ++g_failures;
            std::cerr << "    EXCEPTION in " << test.name << ": " << error.what() << "\n";
        }
        catch (...)
        {
            ++g_failures;
            std::cerr << "    UNKNOWN EXCEPTION in " << test.name << "\n";
        }
        std::cout << (g_failures == before ? "PASS " : "FAIL ") << test.name << "\n";
    }

    if (!skipLive)
    {
        const int before = g_failures;
        try
        {
            TestLiveReadOnlySmoke(true);
        }
        catch (const std::exception& error)
        {
            ++g_failures;
            std::cerr << "    EXCEPTION in LiveReadOnlySmoke: " << error.what() << "\n";
        }
        catch (...)
        {
            ++g_failures;
            std::cerr << "    UNKNOWN EXCEPTION in LiveReadOnlySmoke\n";
        }
        std::cout << (g_failures == before ? "PASS " : "FAIL ") << "LiveReadOnlySmoke\n";
    }
    else
    {
        std::cout << "SKIP LiveReadOnlySmoke (--skip-live)\n";
    }

    std::cout << "\nChecks: " << g_checks << ", failures: " << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
