#include "ErhaiControlIo.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <limits>

#include "HardwareErrors.h"

namespace Erhai::Hardware::Detail
{
namespace
{
constexpr wchar_t kDevicePath[] = L"\\\\.\\ErhaiControl";

class UniqueHandle
{
public:
    explicit UniqueHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~UniqueHandle()
    {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr)
            CloseHandle(handle_);
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept
    {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_;
};

[[nodiscard]] HardwareError LastErrorOrGeneric() noexcept
{
    const DWORD error = GetLastError();
    return MakeWin32Error(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
}
}  // namespace

IoResult ErhaiControlTransport::Invoke(std::uint32_t ioctlCode, std::span<const std::byte> input,
                                       std::span<std::byte> output, bool writeAccess)
{
    const DWORD access = GENERIC_READ | (writeAccess ? GENERIC_WRITE : 0u);
    UniqueHandle handle(CreateFileW(kDevicePath, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle.valid())
        return IoResult{LastErrorOrGeneric(), 0};

    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(
        handle.get(), ioctlCode, input.empty() ? nullptr : const_cast<std::byte*>(input.data()),
        static_cast<DWORD>(input.size()), output.empty() ? nullptr : output.data(),
        static_cast<DWORD>(output.size()), &returned, nullptr);
    if (ok == FALSE)
        return IoResult{LastErrorOrGeneric(), 0};

    return IoResult{{}, static_cast<std::size_t>(returned)};
}
}  // namespace Erhai::Hardware::Detail
