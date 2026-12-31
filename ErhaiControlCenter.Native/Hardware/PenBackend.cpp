#include "PenBackend.h"

#include <array>
#include <cstring>
#include <span>

#include "HardwareAbi.h"
#include "HardwareErrors.h"

namespace Erhai::Hardware::Detail
{
Result<PenState> PenBackend::Read()
{
    constexpr std::size_t kPenStatusSize = sizeof(Abi::PenStatusWire);
    std::array<std::byte, kPenStatusSize> output{};
    const IoResult io = transport_.Invoke(Abi::kIoctlPenGet, {}, output, false);
    if (!io.error.ok())
        return Result<PenState>::failure(io.error);
    if (io.bytesTransferred < kPenStatusSize)
        return Result<PenState>::failure(MakeError(HardwareErrorCode::InvalidData));

    Abi::PenStatusWire raw{};
    std::memcpy(&raw, output.data(), sizeof(raw));

    PenState state;
    state.ready = raw.ready != 0;
    state.docked = raw.present != 0;
    if (raw.batteryPercent >= 0 && raw.batteryPercent <= 100)
        state.batteryPercent = static_cast<int>(raw.batteryPercent);
    state.stage = raw.stage;
    state.chargeStatus = raw.chargeStatus;
    state.chipId = raw.chipId;
    state.firmwareVersion = raw.firmwareVersion;
    state.txVoltageMillivolts = raw.txVoltageMillivolts;
    state.txCurrentMilliamps = raw.txCurrentMilliamps;
    state.hboostCode = raw.hboostCode;
    state.hboostReturn = raw.hboostReturn;
    state.i2cErrors = raw.i2cErrors;
    state.irqCount = raw.irqCount;
    // raw.penAddress is intentionally discarded (privacy: pen BLE MAC).
    return Result<PenState>::success(state);
}
}  // namespace Erhai::Hardware::Detail
