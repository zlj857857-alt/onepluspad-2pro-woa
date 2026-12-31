#pragma once

#include <mutex>

#include "ErhaiControlIo.h"
#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
// Read/write owner for \\.\ErhaiControl torch IOCTLs. All access through this
// object is serialized so a toggle cannot race a brightness adjustment issued
// by the same app instance. The driver has its own mutex as well.
class TorchBackend final
{
public:
    explicit TorchBackend(IErhaiControlTransport& transport) noexcept : transport_(transport) {}

    [[nodiscard]] Result<TorchState> Read();
    [[nodiscard]] Result<TorchState> Set(const TorchSetRequest& request);

private:
    [[nodiscard]] Result<TorchState> ReadUnlocked();

    IErhaiControlTransport& transport_;
    std::mutex mutex_;
};
}  // namespace Erhai::Hardware::Detail
