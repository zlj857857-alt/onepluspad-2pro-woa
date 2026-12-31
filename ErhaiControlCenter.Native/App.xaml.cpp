#include "pch.h"
#include "App.xaml.h"
#include "TrayIcon.h"
#include "SystemControls.h"

#include <commdlg.h>

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;

namespace
{
    bool quitting = false;

    // Matches the C# baseline: shell surfaces and our own process keep the
    // panel open so that clicking the tray or a notification does not dismiss it.
    bool ForegroundKeepsPanelOpen(HWND own)
    {
        HWND foreground = GetForegroundWindow();
        if (!foreground || foreground == own)
            return true;
        DWORD pid = 0;
        GetWindowThreadProcessId(foreground, &pid);
        if (pid == GetCurrentProcessId())
            return true;
        wchar_t cls[128]{};
        GetClassNameW(foreground, cls, 128);
        for (auto const* shell : { L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                   L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland",
                                   L"XamlExplorerHostIslandWindow" })
            if (wcscmp(cls, shell) == 0)
                return true;
        return false;
    }

    std::wstring PickDiagnosticsPath(HWND owner)
    {
        wchar_t path[MAX_PATH]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = owner;
        dialog.lpstrFilter = L"JSON\0*.json\0\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = MAX_PATH;
        dialog.lpstrDefExt = L"json";
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        dialog.lpstrTitle = L"导出诊断";
        if (!GetSaveFileNameW(&dialog))
            return {};
        return path;
    }
}

namespace winrt::ErhaiControlCenterNative::implementation
{
    App::App()
    {
        InitializeComponent();
    }

    App::~App() = default;

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        window = make_self<QuickSettingsWindow>();

        auto checkFocus = [this] {
            if (!quitting && !ForegroundKeepsPanelOpen(window->Handle()))
                window->OnForegroundLost();
        };
        tray = std::make_unique<::ErhaiControlCenterNative::TrayIcon>(
            [this] { Toggle(); },
            [this] { window->ShowPanel(tray->Area()); },
            [this] { Diagnostics(); },
            [this] { ExitApp(); },
            checkFocus);

        window->AppWindow().Closing(
            [this](auto const&, Microsoft::UI::Windowing::AppWindowClosingEventArgs const& args) {
                if (quitting)
                    return;
                args.Cancel(true);
                if (!tray->Available())
                {
                    ExitApp();
                    return;
                }
                window->HidePanel();
            });

        tray->WatchForeground(true);

        if (wcsstr(GetCommandLineW(), L"--show-quick") || !tray->Available())
            window->Toggle(tray->Area());
    }

    void App::Toggle()
    {
        window->Toggle(tray->Area());
    }

    void App::Diagnostics()
    {
        window->HoldPanel(true);
        auto path = PickDiagnosticsPath(window->Handle());
        window->HoldPanel(false);
        if (path.empty())
            return;
        if (Erhai::System::ExportDiagnostics(std::filesystem::path(path)))
            window->Report(L"诊断报告已保存。", false);
        else
            window->Report(L"诊断报告保存失败。", true);
    }

    void App::ExitApp()
    {
        quitting = true;
        window->HoldPanel(false);
        window->HidePanel();
        tray.reset();
        window->Close();
    }
}
