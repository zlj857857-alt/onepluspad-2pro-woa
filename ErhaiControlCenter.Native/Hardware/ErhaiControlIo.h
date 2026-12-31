#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
struct IoResult
{
    HardwareError error{};
    std::size_t bytesTransferred = 0;
};

// Transport seam for TorchBackend/PenBackend. Production opens \\.\ErhaiControl
// per call; tests substitute a deterministic in-memory implementation.
class IErhaiControlTransport
{
public:
    virtual ~IErhaiControlTransport() = default;

    // writeAccess=true requests GENERIC_READ | GENERIC_WRITE; otherwise GENERIC_READ.
    // input/output are the driver's METHOD_BUFFERED in/out buffers.
    virtual IoResult Invoke(std::uint32_t ioctlCode, std::span<const std::byte> input,
                            std::span<std::byte> output, bool writeAccess) = 0;
};

class ErhaiControlTransport final : public IErhaiControlTransport
{
public:
    IoResult Invoke(std::uint32_t ioctlCode, std::span<const std::byte> input,
                    std::span<std::byte> output, bool writeAccess) override;
};
}  // namespace Erhai::Hardware::Detail
