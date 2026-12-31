#pragma once
#include "QuickSettingsWindow.g.h"
#include "Hardware/ErhaiHardware.h"
#include "SystemControls.h"

#include <chrono>
#include <deque>
#include <functional>

namespace winrt::ErhaiControlCenterNative::implementation
{
    struct QuickSettingsWindow : QuickSettingsWindowT<QuickSettingsWindow>
    {
        QuickSettingsWindow();
        ~QuickSettingsWindow();
        void ShowPanel(RECT area);
        void Toggle(RECT area);
        void HidePanel();
        void OnForegroundLost();
        void HoldPanel(bool hold);
        void Report(hstring const& message, bool error);
        void BatteryClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void DetailClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void PlotSizeChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        void GaugeSizeChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        void ThemeClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ResolutionChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void RefreshChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void ScaleChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void KeepClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void RestoreClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void KeepAwakeClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void CaptureClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void EyeComfortClicked(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void TorchToggled(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void TorchLevelChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&);
        HWND Handle() const noexcept { return hwnd; }

    private:
        void FitPanel();
        void SetTheme(Microsoft::UI::Xaml::ElementTheme theme);
        void UpdateTheme();
        void DrawCharts();
        void UpdateGauges();
        void RenderPrimaryDisplay();
        void RenderDisplay(std::optional<Erhai::System::DisplayState> state, bool force = false);
        void RenderTorch(Erhai::Hardware::Result<Erhai::Hardware::TorchState> const& reading);
        void RenderMetrics(Erhai::Hardware::Result<Erhai::Hardware::SystemMetrics> const& reading,
            Erhai::System::MonitorDetails const& details);
        void Preview(std::optional<Erhai::System::DisplayMode> mode, std::optional<int> scale);
        void CompletePreview(bool keep);
        void LaunchShortcut(wchar_t const* uri, wchar_t const* error);
        bool ClearEyeComfort();
        fire_and_forget ReadSnapshot();
        fire_and_forget WriteTorch(bool on, std::uint32_t milliamps, bool adjustOnly = false);

        Erhai::Hardware::ErhaiHardware hardware;
        std::optional<Erhai::System::DisplayState> display;
        std::optional<Erhai::Hardware::TorchState> torch;
        std::vector<Erhai::System::DisplayMode> resolutions;
        std::vector<Erhai::System::DisplayMode> refreshModes;
        std::vector<int> scales;
        std::deque<std::optional<double>> cpuHistory, memoryHistory, downHistory, upHistory;
        std::optional<int> screenBrightness;
        double cpuPercent{}, memoryPercent{};
        std::wstring adapter;
        std::function<long()> rollback;
        std::chrono::steady_clock::time_point deadline;
        Microsoft::UI::Dispatching::DispatcherQueueTimer poll{nullptr}, confirm{nullptr}, dim{nullptr};
        HWND hwnd{};
        winrt::handle keepAwakeRequest;
        bool eyeComfortActive{};
        RECT workArea{};
        bool visible{}, held{}, detailed{}, batteryDetails{}, updatingDisplay{}, updatingTorch{}, sampling{}, writing{};
        bool resizeQueued{};
        std::uint32_t torchMilliamps{250};
        std::optional<std::uint32_t> pendingTorchMilliamps;
        std::optional<bool> pendingTorchPower;
        std::uint64_t torchRevision{};
        bool switchingTorch{};
    };
}

namespace winrt::ErhaiControlCenterNative::factory_implementation
{
    struct QuickSettingsWindow : QuickSettingsWindowT<QuickSettingsWindow, implementation::QuickSettingsWindow> {};
}
