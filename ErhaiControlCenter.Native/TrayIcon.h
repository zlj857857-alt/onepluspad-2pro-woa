#pragma once

#include <functional>
#include <string>
#include <windows.h>
#include <shellapi.h>

namespace ErhaiControlCenterNative
{
    inline constexpr wchar_t TrayWindowClass[] = L"Erhai.ControlCenter.Native.Tray";
    inline constexpr UINT CallbackMessage = WM_APP + 10;
    inline constexpr UINT OpenQuickMessage = WM_APP + 12;
    inline constexpr UINT IconId = 1;
    inline constexpr UINT ExitCommand = 1;
    inline constexpr UINT ExportCommand = 2;

    // Win32 tray host: message-only-ish window, notify icon, popup menu and
    // foreground hook. All callbacks run on the UI thread that created it.
    class TrayIcon
    {
    public:
        using Action = std::function<void()>;

        TrayIcon(Action toggle, Action show, Action diagnostics, Action quit, Action checkFocus);
        ~TrayIcon();

        TrayIcon(TrayIcon const&) = delete;
        TrayIcon& operator=(TrayIcon const&) = delete;

        bool Available() const noexcept { return available; }
        RECT Area() const noexcept;
        void WatchForeground(bool watch);
        void Notify(std::wstring const& title, std::wstring const& text);

    private:
        static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
        static void CALLBACK ForegroundProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);

        void HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
        void Add();
        void RefreshIcon();
        void ShowMenu(POINT point);
        NOTIFYICONDATAW Data(DWORD flags) const noexcept;

        HWND window{};
        HICON lightIcon{};
        HICON darkIcon{};
        HICON activeIcon{};
        HWINEVENTHOOK foregroundHook{};
        UINT taskbarCreated{};
        bool registered{};
        bool available{};

        Action toggle;
        Action show;
        Action diagnostics;
        Action quit;
        Action checkFocus;
    };
}
