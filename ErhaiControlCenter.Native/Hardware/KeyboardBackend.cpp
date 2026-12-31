#include "KeyboardBackend.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <vector>

#include "HardwareErrors.h"

#pragma comment(lib, "advapi32.lib")

namespace Erhai::Hardware::Detail
{
namespace
{
constexpr wchar_t kKeyboardKeyPath[] =
    L"SYSTEM\\CurrentControlSet\\Enum\\ACPI\\ERKB8750\\0\\Device Parameters";
constexpr wchar_t kSummaryValueName[] = L"PogoSummaryV1";
constexpr std::uint32_t kSummaryVersion = 1;
constexpr std::size_t kMinimumSummarySize = 8;
constexpr std::size_t kMaximumSummarySize = 64 * 1024;

[[nodiscard]] std::uint32_t ReadLittleEndian32(const std::byte* bytes) noexcept
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

class RegistryKey
{
public:
    RegistryKey() = default;
    ~RegistryKey()
    {
        if (key_ != nullptr)
            RegCloseKey(key_);
    }
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;

    [[nodiscard]] HKEY* put() noexcept { return &key_; }
    [[nodiscard]] HKEY get() const noexcept { return key_; }

private:
    HKEY key_ = nullptr;
};
}  // namespace

PogoSummaryParse ParsePogoSummary(std::span<const std::byte> value)
{
    PogoSummaryParse parsed;
    if (value.size() < kMinimumSummarySize)
    {
        parsed.error = MakeError(HardwareErrorCode::InvalidData);
        return parsed;
    }

    parsed.state.summaryVersion = ReadLittleEndian32(value.data());
    parsed.state.rawState = ReadLittleEndian32(value.data() + 4);
    if (parsed.state.summaryVersion != kSummaryVersion)
    {
        parsed.error = MakeError(HardwareErrorCode::InvalidData);
        return parsed;
    }

    parsed.state.summaryAvailable = true;
    switch (parsed.state.rawState)
    {
    case 3:
        parsed.state.connected = true;
        break;
    case 1:
    case 2:
    case 4:
        parsed.state.connected = false;
        break;
    default:
        // Unknown states are valid reads, not errors. Keep connected empty.
        break;
    }
    return parsed;
}

Result<KeyboardState> ReadKeyboard()
{
    RegistryKey key;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKeyboardKeyPath, 0, KEY_READ, key.put());
    if (status != ERROR_SUCCESS)
    {
        if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
            return Result<KeyboardState>::success(KeyboardState{});
        return Result<KeyboardState>::failure(MakeWin32Error(static_cast<std::uint32_t>(status)));
    }

    DWORD type = 0;
    DWORD size = 0;
    status = RegQueryValueExW(key.get(), kSummaryValueName, nullptr, &type, nullptr, &size);
    if (status != ERROR_SUCCESS)
    {
        if (status == ERROR_FILE_NOT_FOUND)
            return Result<KeyboardState>::success(KeyboardState{});
        return Result<KeyboardState>::failure(MakeWin32Error(static_cast<std::uint32_t>(status)));
    }

    if (type != REG_BINARY || size < kMinimumSummarySize || size > kMaximumSummarySize)
        return Result<KeyboardState>::failure(MakeError(HardwareErrorCode::InvalidData));

    std::vector<std::byte> buffer(size);
    status = RegQueryValueExW(key.get(), kSummaryValueName, nullptr, &type,
                               reinterpret_cast<LPBYTE>(buffer.data()), &size);
    if (status != ERROR_SUCCESS)
    {
        if (status == ERROR_FILE_NOT_FOUND)
            return Result<KeyboardState>::success(KeyboardState{});
        return Result<KeyboardState>::failure(MakeWin32Error(static_cast<std::uint32_t>(status)));
    }
    if (type != REG_BINARY || size > buffer.size())
        return Result<KeyboardState>::failure(MakeError(HardwareErrorCode::InvalidData));

    PogoSummaryParse parsed = ParsePogoSummary(std::span<const std::byte>(buffer.data(), size));
    if (!parsed.error.ok())
        return Result<KeyboardState>::failure(parsed.error);
    return Result<KeyboardState>::success(std::move(parsed.state));
}
}  // namespace Erhai::Hardware::Detail
