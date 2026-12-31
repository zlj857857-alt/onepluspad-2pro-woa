#pragma once
#include "App.xaml.g.h"
#include "QuickSettingsWindow.xaml.h"
#include <memory>

namespace ErhaiControlCenterNative { class TrayIcon; }

namespace winrt::ErhaiControlCenterNative::implementation
{
    struct App : AppT<App>
    {
        App();
        ~App();
        void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const& args);

    private:
        void Toggle();
        void Diagnostics();
        void ExitApp();
        com_ptr<QuickSettingsWindow> window;
        std::unique_ptr<::ErhaiControlCenterNative::TrayIcon> tray;
    };
}

