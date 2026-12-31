#include "TorchBackend.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "HardwareAbi.h"
#include "HardwareErrors.h"

namespace Erhai::Hardware
{
std::uint32_t TorchMilliampsForPercent(const TorchState& status, int percent) noexcept
{
    if (percent < 0 || !status.canTurnOn())
        return 0;

    const std::uint32_t maximum = std::min(status.maxMilliamps, kTorchMaximumMilliamps);
    const std::uint32_t clampedPercent = static_cast<std::uint32_t>(std::min(percent, 100));
    const std::uint32_t scaled =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(maximum) * clampedPercent) / 100u);
    return std::min(std::max(scaled, kTorchMinimumMilliamps), maximum);
}
}  // namespace Erhai::Hardware

namespace Erhai::Hardware::Detail
{
namespace
{
constexpr std::size_t kTorchStatusSize = sizeof(Abi::TorchStatusWire);

[[nodiscard]] Result<TorchState> DecodeTorchStatus(std::span<const std::byte> bytes)
{
    if (bytes.size() < kTorchStatusSize)
        return Result<TorchState>::failure(MakeError(HardwareErrorCode::InvalidData));

    Abi::TorchStatusWire raw{};
    std::memcpy(&raw, bytes.data(), sizeof(raw));

    TorchState state;
    state.available = raw.available != 0;
    state.lit = raw.lit != 0;
    state.milliamps = raw.milliamps;
    state.maxMilliamps = raw.maxMilliamps;
    state.remainingSeconds = raw.remainingSeconds;
    state.faults = raw.faults;
    state.status1 = raw.status1;
    state.status2 = raw.status2;
    state.status3 = raw.status3;
    state.revision = raw.revision;
    state.channelEnabled = raw.channelEnabled;
    state.moduleEnabled = raw.moduleEnabled;
    state.reserved = raw.reserved;
    return Result<TorchState>::success(state);
}
}  // namespace

Result<TorchState> TorchBackend::ReadUnlocked()
{
    std::array<std::byte, kTorchStatusSize> output{};
    const IoResult io = transport_.Invoke(Abi::kIoctlTorchGet, {}, output, false);
    if (!io.error.ok())
        return Result<TorchState>::failure(io.error);
    if (io.bytesTransferred < kTorchStatusSize)
        return Result<TorchState>::failure(MakeError(HardwareErrorCode::InvalidData));
    return DecodeTorchStatus(output);
}

Result<TorchState> TorchBackend::Read()
{
    std::lock_guard<std::mutex> guard(mutex_);
    return ReadUnlocked();
}

Result<TorchState> TorchBackend::Set(const TorchSetRequest& request)
{
    if (request.timeoutSeconds > kTorchMaximumTimeoutSeconds)
        return Result<TorchState>::failure(MakeError(HardwareErrorCode::InvalidArgument));

    std::lock_guard<std::mutex> guard(mutex_);

    // Re-read immediately before writing. The UI's last poll may be stale, and
    // the maximum current/fault state is part of the driver contract.
    const Result<TorchState> current = ReadUnlocked();
    if (!current)
        return Result<TorchState>::failure(current.error);
    if (!current->available)
        return Result<TorchState>::failure(MakeError(HardwareErrorCode::NotSupported));
    if (request.adjustOnly && !current->lit)
        return current;

    Abi::TorchSetRequestWire wire{};
    if (request.on)
    {
        if (current->faults != 0 || current->maxMilliamps < kTorchMinimumMilliamps)
            return Result<TorchState>::failure(MakeError(HardwareErrorCode::DeviceFault));

        const std::uint32_t maximum = std::min(current->maxMilliamps, kTorchMaximumMilliamps);
        const std::uint32_t milliamps = request.milliamps == 0 ? maximum : request.milliamps;
        if (milliamps < kTorchMinimumMilliamps || milliamps > maximum)
            return Result<TorchState>::failure(MakeError(HardwareErrorCode::InvalidArgument));
        if (request.adjustOnly && current->milliamps == milliamps &&
            request.timeoutSeconds == 0 && current->remainingSeconds == 0)
            return current;

        wire.mode = 1;
        wire.milliamps = milliamps;
        wire.timeoutSeconds = request.timeoutSeconds;
    }
    else
    {
        // Off is deliberately allowed even while a fault is reported. This is
        // the recovery path; only reading/writing an unavailable device is refused.
        wire.mode = 0;
        wire.milliamps = 0;
        wire.timeoutSeconds = 0;
    }

    const std::span<const std::byte> input(reinterpret_cast<const std::byte*>(&wire), sizeof(wire));
    std::array<std::byte, kTorchStatusSize> output{};
    const IoResult io = transport_.Invoke(Abi::kIoctlTorchSet, input, output, true);
    if (!io.error.ok())
        return Result<TorchState>::failure(io.error);
    if (io.bytesTransferred < kTorchStatusSize)
        return Result<TorchState>::failure(MakeError(HardwareErrorCode::InvalidData));
    return DecodeTorchStatus(output);
}
}  // namespace Erhai::Hardware::Detail
