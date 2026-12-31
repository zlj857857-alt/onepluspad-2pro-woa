#pragma once

// Internal erhai driver ABI. Values are checked against
// 06_.../src_erhai_audio/erhai_ctrl_ioctl.h and the C# baseline.
// These are wire structs: keep them trivially copyable and layout-checked.

#include <cstddef>
#include <cstdint>

namespace Erhai::Hardware::Abi
{
consteval std::uint32_t MakeCtlCode(std::uint32_t deviceType, std::uint32_t function,
                                    std::uint32_t method, std::uint32_t access) noexcept
{
    return (deviceType << 16) | (access << 14) | (function << 2) | method;
}

inline constexpr std::uint32_t kFileDeviceUnknown = 0x00000022u;
inline constexpr std::uint32_t kMethodBuffered = 0u;
inline constexpr std::uint32_t kFileAnyAccess = 0u;

inline constexpr std::uint32_t kIoctlTorchGet =
    MakeCtlCode(kFileDeviceUnknown, 0x910u, kMethodBuffered, kFileAnyAccess);
inline constexpr std::uint32_t kIoctlTorchSet =
    MakeCtlCode(kFileDeviceUnknown, 0x911u, kMethodBuffered, kFileAnyAccess);
inline constexpr std::uint32_t kIoctlPenGet =
    MakeCtlCode(kFileDeviceUnknown, 0x912u, kMethodBuffered, kFileAnyAccess);

static_assert(kIoctlTorchGet == 0x222440u);
static_assert(kIoctlTorchSet == 0x222444u);
static_assert(kIoctlPenGet == 0x222448u);

// ERHAI_TORCH_SET_REQ
struct alignas(4) TorchSetRequestWire
{
    std::uint32_t mode;        // 0=off, 1=on; the backend never sends toggle (2).
    std::uint32_t milliamps;
    std::uint32_t timeoutSeconds;
};
static_assert(sizeof(TorchSetRequestWire) == 12);

// ERHAI_TORCH_STATUS
struct alignas(4) TorchStatusWire
{
    std::uint32_t available;
    std::uint32_t lit;
    std::uint32_t milliamps;
    std::uint32_t maxMilliamps;
    std::uint32_t remainingSeconds;
    std::uint32_t faults;
    std::uint8_t status1;
    std::uint8_t status2;
    std::uint8_t status3;
    std::uint8_t revision;
    std::uint8_t channelEnabled;
    std::uint8_t moduleEnabled;
    std::uint16_t reserved;
};
static_assert(sizeof(TorchStatusWire) == 32);
static_assert(offsetof(TorchStatusWire, faults) == 20);
static_assert(offsetof(TorchStatusWire, revision) == 27);
static_assert(offsetof(TorchStatusWire, reserved) == 30);

// ERHAI_PENCHG_STATUS, 56 bytes. PenAddr and the reserved fields are kept only
// for size/layout fidelity; the backend deliberately does not expose PenAddr.
struct alignas(8) PenStatusWire
{
    std::uint32_t ready;
    std::uint32_t present;
    std::uint16_t chipId;
    std::uint16_t firmwareVersion;
    std::int32_t batteryPercent;
    std::uint64_t penAddress;
    std::uint32_t txVoltageMillivolts;
    std::uint32_t txCurrentMilliamps;
    std::uint32_t hboostCode;
    std::uint32_t hboostReturn;
    std::uint32_t i2cErrors;
    std::uint32_t irqCount;
    std::uint32_t stage;
    std::uint32_t chargeStatus;
};
static_assert(sizeof(PenStatusWire) == 56);
static_assert(offsetof(PenStatusWire, batteryPercent) == 12);
static_assert(offsetof(PenStatusWire, penAddress) == 16);
static_assert(offsetof(PenStatusWire, stage) == 48);
static_assert(offsetof(PenStatusWire, chargeStatus) == 52);
}  // namespace Erhai::Hardware::Abi
