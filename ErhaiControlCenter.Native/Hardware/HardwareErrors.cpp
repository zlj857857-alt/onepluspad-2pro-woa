#include "HardwareErrors.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace Erhai::Hardware
{
const wchar_t* HardwareErrorCodeName(HardwareErrorCode code) noexcept
{
    switch (code)
    {
    case HardwareErrorCode::None:
        return L"None";
    case HardwareErrorCode::DeviceUnavailable:
        return L"DeviceUnavailable";
    case HardwareErrorCode::DriverNotReady:
        return L"DriverNotReady";
    case HardwareErrorCode::AccessDenied:
        return L"AccessDenied";
    case HardwareErrorCode::NotSupported:
        return L"NotSupported";
    case HardwareErrorCode::DeviceFault:
        return L"DeviceFault";
    case HardwareErrorCode::InvalidArgument:
        return L"InvalidArgument";
    case HardwareErrorCode::InvalidData:
        return L"InvalidData";
    case HardwareErrorCode::IoFailure:
        return L"IoFailure";
    }
    return L"Unknown";
}

std::wstring DescribeHardwareError(const HardwareError& error)
{
    if (error.ok())
        return L"OK";

    std::wstring text = HardwareErrorCodeName(error.code);
    if (error.win32Error == 0)
        return text;

    text += L" (Win32 ";
    text += std::to_wstring(error.win32Error);

    wchar_t* message = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error.win32Error, 0, reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    if (length != 0 && message != nullptr)
    {
        std::wstring detail(message, length);
        while (!detail.empty() && (detail.back() == L'\r' || detail.back() == L'\n' || detail.back() == L' ' ||
                                   detail.back() == L'\t'))
        {
            detail.pop_back();
        }
        if (!detail.empty())
        {
            text += L": ";
            text += detail;
        }
    }
    if (message != nullptr)
        LocalFree(message);
    text += L")";
    return text;
}
}  // namespace Erhai::Hardware

namespace Erhai::Hardware::Detail
{
HardwareError MakeError(HardwareErrorCode code, std::uint32_t win32Error) noexcept
{
    return HardwareError{code, win32Error};
}

HardwareError MakeWin32Error(std::uint32_t win32Error) noexcept
{
    if (win32Error == ERROR_SUCCESS)
        return {};

    HardwareErrorCode code = HardwareErrorCode::IoFailure;
    switch (win32Error)
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_HANDLE:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_NO_MORE_ITEMS:
#ifdef ERROR_NO_SUCH_DEVICE
    case ERROR_NO_SUCH_DEVICE:
#endif
#ifdef ERROR_DEVICE_NOT_CONNECTED
    case ERROR_DEVICE_NOT_CONNECTED:
#endif
#ifdef ERROR_DEVICE_NOT_AVAILABLE
    case ERROR_DEVICE_NOT_AVAILABLE:
#endif
        code = HardwareErrorCode::DeviceUnavailable;
        break;
    case ERROR_NOT_READY:
        code = HardwareErrorCode::DriverNotReady;
        break;
    case ERROR_ACCESS_DENIED:
        code = HardwareErrorCode::AccessDenied;
        break;
    case ERROR_INVALID_FUNCTION:
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED:
        code = HardwareErrorCode::NotSupported;
        break;
    case ERROR_INVALID_PARAMETER:
        code = HardwareErrorCode::InvalidArgument;
        break;
    case ERROR_INVALID_DATA:
    case ERROR_INSUFFICIENT_BUFFER:
    case ERROR_BUFFER_OVERFLOW:
        code = HardwareErrorCode::InvalidData;
        break;
    case ERROR_GEN_FAILURE:
#ifdef ERROR_DEVICE_HARDWARE_ERROR
    case ERROR_DEVICE_HARDWARE_ERROR:
#endif
        code = HardwareErrorCode::DeviceFault;
        break;
    default:
        code = HardwareErrorCode::IoFailure;
        break;
    }
    return HardwareError{code, win32Error};
}
}  // namespace Erhai::Hardware::Detail
