#include "pch.h"
#include "TrayIcon.h"

#include <shellapi.h>
#include <algorithm>
#include <optional>

namespace
{
    constexpr UINT startupCommand = 3;
    constexpr wchar_t startupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t startupValue[] = L"ErhaiControlCenter.Native";

    std::optional<bool> StartupEnabled()
    {
        DWORD bytes{};
        LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, startupKey, startupValue,
            RRF_RT_REG_SZ, nullptr, nullptr, &bytes);
        if (result == ERROR_SUCCESS)
            return bytes > sizeof(wchar_t);
        if (result == ERROR_FILE_NOT_FOUND)
            return false;
        return std::nullopt;
    }

    bool SetStartupEnabled(bool enabled)
    {
        if (!enabled)
        {
            LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, startupKey, startupValue);
            return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
        }

        wchar_t executable[MAX_PATH]{};
        auto length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
        if (!length || length >= ARRAYSIZE(executable))
            return false;

        std::wstring command = L"\"" + std::wstring(executable, length) + L"\" --tray";
        if (command.size() >= MAX_PATH)
            return false;

        return RegSetKeyValueW(HKEY_CURRENT_USER, startupKey, startupValue, REG_SZ,
            command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }

    ErhaiControlCenterNative::TrayIcon*& Instance() noexcept
    {
        static ErhaiControlCenterNative::TrayIcon* instance{};
        return instance;
    }

    std::wstring ModuleDirectory()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring full(path);
        auto const slash = full.find_last_of(L"\\/");
        return slash == std::wstring::npos ? std::wstring{} : full.substr(0, slash + 1);
    }

    HICON LoadTrayIcon(wchar_t const* name)
    {
        auto const path = ModuleDirectory() + L"Assets\\" + name;
        return reinterpret_cast<HICON>(LoadImageW(nullptr, path.c_str(), IMAGE_ICON, 0, 0,
            LR_LOADFROMFILE | LR_DEFAULTSIZE));
    }

    bool TaskbarUsesLightTheme()
    {
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &key) != ERROR_SUCCESS)
            return true;
        DWORD value = 1;
        DWORD size = sizeof(value);
        RegQueryValueExW(key, L"SystemUsesLightTheme", nullptr, nullptr,
            reinterpret_cast<LPBYTE>(&value), &size);
        RegCloseKey(key);
        return value != 0;
    }
}

namespace ErhaiControlCenterNative
{
    TrayIcon::TrayIcon(Action onToggle, Action onShow, Action onDiagnostics, Action onQuit, Action onCheckFocus)
        : toggle(std::move(onToggle)), show(std::move(onShow)), diagnostics(std::move(onDiagnostics)),
          quit(std::move(onQuit)), checkFocus(std::move(onCheckFocus))
    {
        Instance() = this;
        lightIcon = LoadTrayIcon(L"TrayOnLight.ico");
        darkIcon = LoadTrayIcon(L"TrayOnDark.ico");
        activeIcon = TaskbarUsesLightTheme() ? lightIcon : darkIcon;
        if (!activeIcon)
            activeIcon = LoadIconW(nullptr, IDI_APPLICATION);

        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        WNDCLASSW cls{};
        cls.lpfnWndProc = WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = TrayWindowClass;
        registered = RegisterClassW(&cls) != 0;
        if (registered)
            window = CreateWindowExW(WS_EX_TOOLWINDOW, TrayWindowClass, TrayWindowClass, WS_POPUP, 0, 0, 0, 0,
                nullptr, nullptr, cls.hInstance, nullptr);
        if (window)
            Add();
    }

    TrayIcon::~TrayIcon()
    {
        WatchForeground(false);
        if (available)
        {
            auto data = Data(0);
            Shell_NotifyIconW(NIM_DELETE, &data);
            available = false;
        }
        if (window)
            DestroyWindow(window);
        if (registered)
            UnregisterClassW(TrayWindowClass, GetModuleHandleW(nullptr));
        if (lightIcon)
            DestroyIcon(lightIcon);
        if (darkIcon)
            DestroyIcon(darkIcon);
        if (Instance() == this)
            Instance() = nullptr;
    }

    NOTIFYICONDATAW TrayIcon::Data(DWORD flags) const noexcept
    {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = window;
        data.uID = IconId;
        data.uFlags = flags;
        data.uCallbackMessage = CallbackMessage;
        data.hIcon = activeIcon;
        wcscpy_s(data.szTip, L"Erhai 控制中心（原生版）");
        return data;
    }

    void TrayIcon::Add()
    {
        auto data = Data(NIF_MESSAGE | NIF_ICON | NIF_TIP);
        available = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    }

    void TrayIcon::RefreshIcon()
    {
        HICON next = TaskbarUsesLightTheme() ? lightIcon : darkIcon;
        if (!next)
            next = LoadIconW(nullptr, IDI_APPLICATION);
        if (next == activeIcon || !available)
        {
            activeIcon = next;
            return;
        }
        activeIcon = next;
        auto data = Data(NIF_ICON);
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    void TrayIcon::Notify(std::wstring const& title, std::wstring const& text)
    {
        if (!available)
            return;
        auto data = Data(NIF_INFO);
        data.dwInfoFlags = NIIF_INFO;
        wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
        wcsncpy_s(data.szInfo, text.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    RECT TrayIcon::Area() const noexcept
    {
        POINT cursor{};
        GetCursorPos(&cursor);
        NOTIFYICONIDENTIFIER id{};
        id.cbSize = sizeof(id);
        id.hWnd = window;
        id.uID = IconId;
        RECT rect{};
        auto monitor = SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect))
            ? MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST)
            : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info))
            return info.rcWork;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &rect, 0);
        return rect;
    }

    void TrayIcon::WatchForeground(bool watch)
    {
        if (watch && !foregroundHook)
            foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                nullptr, ForegroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
        else if (!watch && foregroundHook)
        {
            UnhookWinEvent(foregroundHook);
            foregroundHook = nullptr;
        }
    }

    void TrayIcon::ShowMenu(POINT point)
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        auto startup = StartupEnabled();
        UINT startupFlags = MF_STRING;
        if (!startup)
            startupFlags |= MF_GRAYED;
        else if (*startup)
            startupFlags |= MF_CHECKED;

        UINT command = 0;
        if (AppendMenuW(menu, MF_STRING, ExportCommand, L"导出诊断") &&
            AppendMenuW(menu, startupFlags, startupCommand, L"开机自启") &&
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr) &&
            AppendMenuW(menu, MF_STRING, ExitCommand, L"退出"))
        {
            SetForegroundWindow(window);
            command = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                point.x, point.y, window, nullptr);
            PostMessageW(window, WM_NULL, 0, 0);
        }
        DestroyMenu(menu);
        if (command == ExitCommand)
        {
            auto exit = quit;
            exit();
        }
        else if (command == ExportCommand)
            diagnostics();
        else if (command == startupCommand && startup && !SetStartupEnabled(!*startup))
            MessageBoxW(window, L"无法更改当前用户的开机自启设置。", L"Erhai 控制中心", MB_OK | MB_ICONWARNING);
    }

    void TrayIcon::HandleMessage(UINT message, WPARAM, LPARAM lParam)
    {
        if (message == CallbackMessage)
        {
            switch (LOWORD(lParam))
            {
            case WM_LBUTTONUP:
            case NIN_KEYSELECT:
                toggle();
                break;
            case WM_RBUTTONUP:
            case WM_CONTEXTMENU:
            {
                POINT point{};
                GetCursorPos(&point);
                ShowMenu(point);
                break;
            }
            }
        }
        else if (message == OpenQuickMessage)
            show();
        else if (message == taskbarCreated)
            Add();
        else if (message == WM_SETTINGCHANGE || message == WM_THEMECHANGED)
            RefreshIcon();
    }

    LRESULT CALLBACK TrayIcon::WindowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (auto* self = Instance())
            self->HandleMessage(message, wParam, lParam);
        return DefWindowProcW(handle, message, wParam, lParam);
    }

    void CALLBACK TrayIcon::ForegroundProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
    {
        if (auto* self = Instance(); self && self->checkFocus)
            self->checkFocus();
    }
}
