#pragma once

#include <compare>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Erhai::System
{
    struct DisplayMode
    {
        unsigned width{};
        unsigned height{};
        unsigned hertz{};
        auto operator<=>(DisplayMode const&) const = default;
    };

    struct DisplayScale
    {
        int current{};
        std::vector<int> options;
    };

    struct DisplayState
    {
        std::wstring device;
        DisplayMode current;
        std::vector<DisplayMode> modes;
        std::optional<DisplayScale> scale;
    };

    struct AudioState
    {
        int volume{};
        bool muted{};
    };

    struct MonitorDetails
    {
        std::optional<double> cpuTemperature;
        std::wstring gpuName;
        std::optional<double> gpuPercent;
        std::optional<std::uint64_t> diskUsed;
        std::optional<std::uint64_t> diskTotal;
        std::optional<int> brightness;
        std::uint64_t uptimeMinutes{};
        unsigned logicalCores{};
        std::wstring windowsVersion;
    };

    std::optional<DisplayState> ReadDisplay();
    long ValidateDisplayMode(std::wstring const& device, DisplayMode mode);
    long SetDisplayMode(std::wstring const& device, DisplayMode mode);
    long RestoreDisplayMode(std::wstring const& device, DisplayMode mode);
    long SetDisplayScale(std::wstring const& device, int percent);
    std::optional<int> ReadBrightness();
    bool SetBrightness(int percent);
    std::optional<AudioState> ReadAudio();
    bool SetVolume(int percent);
    bool SetMuted(bool muted);
    std::wstring_view ReadChargeProtocol();
    MonitorDetails ReadMonitorDetails(bool detailed);
    bool ExportDiagnostics(std::filesystem::path const& destination);
}
