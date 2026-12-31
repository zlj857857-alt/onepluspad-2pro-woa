#include "pch.h"
#include "App.xaml.h"
#include "TrayIcon.h"

// Unpackaged WinUI 3 entry point. The Windows App SDK bootstrapper is linked
// in by the NuGet native targets (MddBootstrapAutoInitializer.cpp).
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR commandLine, int)
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    HANDLE instance = CreateMutexW(nullptr, TRUE, L"Local\\ErhaiControlCenter.Native");
    if (!instance)
        return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (wcscmp(commandLine, L"--tray") == 0)
        {
            CloseHandle(instance);
            return 0;
        }
        // A second launch asks the running tray window to open the panel.
        HWND existing = nullptr;
        for (int attempt = 0; attempt < 20 && !existing; ++attempt)
        {
            existing = FindWindowW(ErhaiControlCenterNative::TrayWindowClass, nullptr);
            if (!existing)
                Sleep(50);
        }
        if (existing)
            PostMessageW(existing, ErhaiControlCenterNative::OpenQuickMessage, 0, 0);
        CloseHandle(instance);
        return 0;
    }

    winrt::Microsoft::UI::Xaml::Application::Start([](auto&&) {
        winrt::make<winrt::ErhaiControlCenterNative::implementation::App>();
    });

    ReleaseMutex(instance);
    CloseHandle(instance);
    winrt::uninit_apartment();
    return 0;
}
