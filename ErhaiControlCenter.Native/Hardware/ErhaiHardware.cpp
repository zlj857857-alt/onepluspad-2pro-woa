#include "ErhaiHardware.h"

#include "BatteryBackend.h"
#include "ErhaiControlIo.h"
#include "KeyboardBackend.h"
#include "PenBackend.h"
#include "SystemMetrics.h"
#include "TorchBackend.h"

namespace Erhai::Hardware
{
struct ErhaiHardware::Impl
{
    // Declaration order matters: the backends hold references to control.
    Detail::ErhaiControlTransport control;
    Detail::TorchBackend torch{control};
    Detail::PenBackend pen{control};
    Detail::SystemMetricsSampler metrics;
};

ErhaiHardware::ErhaiHardware() : impl_(std::make_unique<Impl>()) {}
ErhaiHardware::~ErhaiHardware() = default;
ErhaiHardware::ErhaiHardware(ErhaiHardware&&) noexcept = default;
ErhaiHardware& ErhaiHardware::operator=(ErhaiHardware&&) noexcept = default;

Result<BatteryState> ErhaiHardware::ReadBattery(bool includeDetails)
{
    return Detail::ReadBattery(includeDetails);
}

Result<TorchState> ErhaiHardware::ReadTorch()
{
    return impl_->torch.Read();
}

Result<TorchState> ErhaiHardware::SetTorch(const TorchSetRequest& request)
{
    return impl_->torch.Set(request);
}

Result<PenState> ErhaiHardware::ReadPen()
{
    return impl_->pen.Read();
}

Result<KeyboardState> ErhaiHardware::ReadKeyboard()
{
    return Detail::ReadKeyboard();
}

Result<SystemMetrics> ErhaiHardware::ReadSystemMetrics()
{
    return impl_->metrics.Sample();
}
}  // namespace Erhai::Hardware
