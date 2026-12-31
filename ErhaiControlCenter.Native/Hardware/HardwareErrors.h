#pragma once

#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
// Maps a Win32 error from GetLastError()/DeviceIoControl/registry/SetupAPI to
// the stable public category. Never throws. Passing 0 returns success.
[[nodiscard]] HardwareError MakeWin32Error(std::uint32_t win32Error) noexcept;

[[nodiscard]] HardwareError MakeError(HardwareErrorCode code, std::uint32_t win32Error = 0) noexcept;
}  // namespace Erhai::Hardware::Detail
