#pragma once

#include "ErhaiControlIo.h"
#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
class PenBackend final
{
public:
    explicit PenBackend(IErhaiControlTransport& transport) noexcept : transport_(transport) {}

    [[nodiscard]] Result<PenState> Read();

private:
    IErhaiControlTransport& transport_;
};
}  // namespace Erhai::Hardware::Detail
