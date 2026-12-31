#include "pch.h"
#include "QuickSettingsWindow.xaml.h"
#include "QuickSettingsWindow.g.cpp"
#include "QuickSettingsWindow.xaml.g.hpp"

#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>
#include <magnification.h>
#include <shellscalingapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

using namespace winrt;
using namespace winrt::Microsoft::UI;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Windows::Foundation;
using namespace std::chrono_literals;
namespace hardware = Erhai::Hardware;

namespace
{
    MAGCOLOREFFECT const normalColor = {{
        {1, 0, 0, 0, 0},
        {0, 1, 0, 0, 0},
        {0, 0, 1, 0, 0},
        {0, 0, 0, 1, 0},
        {0, 0, 0, 0, 1},
    }};
    MAGCOLOREFFECT const warmColor = {{
        {1, 0, 0, 0, 0},
        {0, 0.88f, 0, 0, 0},
        {0, 0, 0.72f, 0, 0},
        {0, 0, 0, 1, 0},
        {0, 0, 0, 0, 1},
    }};

    bool SameColorEffect(MAGCOLOREFFECT const& left, MAGCOLOREFFECT const& right)
    {
        for (std::size_t row = 0; row < 5; ++row)
            for (std::size_t column = 0; column < 5; ++column)
                if (std::abs(left.transform[row][column] - right.transform[row][column]) > 0.0001f)
                    return false;
        return true;
    }

    constexpr auto unknown = L"未知";
    constexpr double gib = 1024.0 * 1024 * 1024;
    constexpr size_t sampleCount = 30;
    using Series = std::deque<std::optional<double>>;

    template<typename Value>
    std::wstring FormatReading(std::optional<Value> const& value, std::wstring_view unit)
    {
        return value ? std::format(L"{}{}", *value, unit) : std::wstring(unknown);
    }

    std::wstring Decimal(std::optional<double> const& value, std::wstring_view unit)
    {
        return value ? std::format(L"{:.2f}{}", *value, unit) : std::wstring(unknown);
    }

    std::wstring MemorySize(std::optional<std::uint64_t> bytes, std::wstring_view unit = L"GiB")
    {
        return bytes ? std::format(L"{:.1f} {}", *bytes / gib, unit) : unknown;
    }

    std::wstring Bytes(double bytes)
    {
        if (bytes >= 1e9) return std::format(L"{:.1f} GB", bytes / 1e9);
        if (bytes >= 1e6) return std::format(L"{:.1f} MB", bytes / 1e6);
        if (bytes >= 1e3) return std::format(L"{:.1f} KB", bytes / 1e3);
        return std::format(L"{:.0f} B", bytes);
    }

    std::wstring Rate(std::optional<double> bytes)
    {
        return bytes ? L" " + Bytes(*bytes) + L"/s" : L" 未知";
    }

    std::wstring Percent(std::optional<double> value)
    {
        return value ? std::format(L"{:.0f}%", *value) : unknown;
    }

    void AddSample(Series& history, std::optional<double> value)
    {
        if (history.size() == sampleCount) history.pop_front();
        history.push_back(value);
    }

    double SmoothTangent(double previous, double next)
    {
        return previous * next > 0 ? 2 * previous * next / (previous + next) : 0;
    }

    void Plot(Canvas const& canvas, Shapes::Path const& line, Shapes::Path const& area,
        Series const& samples, double maximum)
    {
        const auto width = canvas.ActualWidth();
        const auto height = canvas.ActualHeight();
        if (width <= 2 || height <= 2) return;
        Media::PathGeometry stroke, fill;
        auto point = [](double horizontal, double vertical) {
            return Point{static_cast<float>(horizontal), static_cast<float>(vertical)};
        };
        auto values = samples;
        for (auto& value : values)
            if (value) *value = height - 1 - std::clamp(*value / std::max(1.0, maximum), 0.0, 1.0) * (height - 2);
        const double step = (width - 2) / (sampleCount - 1);
        const double offset = (sampleCount - values.size()) * step + 1;
        for (size_t index = 0; index + 1 < values.size(); ++index)
        {
            if (!values[index] || !values[index + 1]) continue;
            double first = *values[index];
            const double start = offset + index * step;
            double left = start;
            Media::PathFigure curve, region;
            curve.StartPoint(point(start, first));
            curve.IsFilled(false);
            region.StartPoint(curve.StartPoint());
            region.IsFilled(true);
            region.IsClosed(true);
            while (index + 1 < values.size() && values[index + 1])
            {
                const double right = left + step;
                const double end = *values[index + 1];
                const double change = end - first;
                const double leftTangent = index > 0 && values[index - 1]
                    ? SmoothTangent(first - *values[index - 1], change) : change;
                const double rightTangent = index + 2 < values.size() && values[index + 2]
                    ? SmoothTangent(change, *values[index + 2] - end) : change;
                auto append = [&](Media::PathFigure const& figure) {
                    Media::BezierSegment segment;
                    segment.Point1(point(left + step / 3, first + leftTangent / 3));
                    segment.Point2(point(right - step / 3, end - rightTangent / 3));
                    segment.Point3(point(right, end));
                    figure.Segments().Append(segment);
                };
                append(curve);
                append(region);
                left = right;
                first = end;
                ++index;
            }
            for (double baseline : {left, start})
            {
                Media::LineSegment segment;
                segment.Point(point(baseline, height));
                region.Segments().Append(segment);
            }
            stroke.Figures().Append(curve);
            fill.Figures().Append(region);
        }
        line.Data(stroke);
        area.Data(fill);
    }

    std::wstring KeyboardText(hardware::Result<hardware::KeyboardState> const& reading)
    {
        if (!reading || !reading->summaryAvailable) return L"状态未知 · 电量 —";
        switch (reading->rawState)
        {
        case 1: return L"未连接 · 电量 —";
        case 2: return L"正在连接 · 电量 —";
        case 3: return L"已连接 · 电量 —";
        case 4: return L"驱动未就绪 · 电量 —";
        default: return L"状态未知 · 电量 —";
        }
    }
}

namespace winrt::ErhaiControlCenterNative::implementation
{
    namespace system = Erhai::System;
    QuickSettingsWindow::QuickSettingsWindow()
    {
        InitializeComponent();
        check_hresult(this->m_inner.as<::IWindowNative>()->get_WindowHandle(&hwnd));
        auto presenter = AppWindow().Presenter().as<Windowing::OverlappedPresenter>();
        presenter.SetBorderAndTitleBar(false, false);
        presenter.IsResizable(false);
        presenter.IsMinimizable(false);
        presenter.IsMaximizable(false);
        presenter.IsAlwaysOnTop(true);
        AppWindow().IsShownInSwitchers(false);
        const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));

        poll = DispatcherQueue().CreateTimer();
        poll.Interval(1s);
        poll.Tick([weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get()) self->ReadSnapshot();
        });
        confirm = DispatcherQueue().CreateTimer();
        confirm.Interval(250ms);
        confirm.Tick([weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get())
            {
                const auto seconds = std::chrono::ceil<std::chrono::seconds>(
                    self->deadline - std::chrono::steady_clock::now()).count();
                if (seconds <= 0) self->CompletePreview(false);
                else self->Confirmation().Message(hstring(std::format(L"{} 秒后恢复", seconds)));
            }
        });
        dim = DispatcherQueue().CreateTimer();
        dim.Interval(120ms);
        dim.IsRepeating(false);
        dim.Tick([weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get(); self && !self->writing && self->pendingTorchMilliamps &&
                self->torch && self->torch->canAdjust())
            {
                const auto target = *std::exchange(self->pendingTorchMilliamps, std::nullopt);
                self->WriteTorch(true, target, true);
            }
        });
        Root().ActualThemeChanged([weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get())
                self->UpdateTheme();
        });
        UpdateTheme();
        auto resized = [weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get(); self && self->visible && !self->resizeQueued)
            {
                self->resizeQueued = self->DispatcherQueue().TryEnqueue([weak] {
                    if (auto window = weak.get())
                    {
                        window->resizeQueued = false;
                        window->FitPanel();
                    }
                });
            }
        };
        PanelHeader().SizeChanged(resized);
        PanelBody().SizeChanged(resized);
        PanelFooter().SizeChanged(resized);
        Closed([weak = get_weak()](auto const&, auto const&) {
            if (auto self = weak.get())
                self->ClearEyeComfort();
        });
    }

    QuickSettingsWindow::~QuickSettingsWindow()
    {
        if (!ClearEyeComfort())
            MagUninitialize();
    }

    void QuickSettingsWindow::Toggle(RECT area)
    {
        if (visible)
            HidePanel();
        else
            ShowPanel(area);
    }

    void QuickSettingsWindow::ShowPanel(RECT area)
    {
        visible = true;
        workArea = area;
        Scroller().ChangeView(nullptr, 0.0, nullptr, true);
        FitPanel();
        Activate();
        FitPanel();
        SetForegroundWindow(hwnd);
        poll.Start();
        ReadSnapshot();
    }

    void QuickSettingsWindow::HidePanel()
    {
        if (!visible || held) return;
        visible = false;
        poll.Stop();
        AppWindow().Hide();
        CompletePreview(false);
    }

    void QuickSettingsWindow::HoldPanel(bool hold)
    {
        held = hold;
    }

    void QuickSettingsWindow::OnForegroundLost()
    {
        if (!rollback) HidePanel();
    }

    void QuickSettingsWindow::FitPanel()
    {
        if (!visible) return;
        const auto anchor = MonitorFromRect(&workArea, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(anchor, &monitor))
            workArea = monitor.rcWork;
        UINT dpi = 96, dpiY = 96;
        if (FAILED(GetDpiForMonitor(anchor, MDT_EFFECTIVE_DPI, &dpi, &dpiY)))
            dpi = GetDpiForWindow(hwnd);
        const double scale = dpi ? dpi / 96.0 : 1.0;
        const int workWidth = workArea.right - workArea.left;
        const int workHeight = workArea.bottom - workArea.top;
        if (workWidth <= 0 || workHeight <= 0) return;
        const int margin = std::min(static_cast<int>(std::lround(12 * scale)), (std::min(workWidth, workHeight) - 1) / 2);
        const int physicalWidth = std::min(workWidth - 2 * margin, static_cast<int>(std::lround(456 * scale)));
        const int heightLimit = workHeight - 2 * margin;
        const auto padding = Root().Padding();
        const float contentWidth = static_cast<float>(std::max(1.0, physicalWidth / scale - padding.Left - padding.Right));
        const float unconstrained = std::numeric_limits<float>::infinity();
        PanelHeader().Measure({contentWidth, unconstrained});
        PanelBody().Measure({contentWidth, unconstrained});
        PanelFooter().Measure({contentWidth, unconstrained});
        const auto height = PanelHeader().DesiredSize().Height + PanelBody().DesiredSize().Height +
            PanelFooter().DesiredSize().Height + padding.Top + padding.Bottom + 2 * Root().RowSpacing();
        const int desiredHeight = static_cast<int>(std::ceil(height * scale));
        const bool needsScroll = desiredHeight > heightLimit;
        auto scroller = Scroller();
        const auto scrollMode = needsScroll ? ScrollMode::Enabled : ScrollMode::Disabled;
        if (scroller.VerticalScrollMode() != scrollMode)
        {
            if (!needsScroll)
                scroller.ChangeView(nullptr, 0.0, nullptr, true);
            scroller.VerticalScrollMode(scrollMode);
            scroller.VerticalScrollBarVisibility(needsScroll ? ScrollBarVisibility::Auto : ScrollBarVisibility::Disabled);
        }
        const int physicalHeight = std::min(heightLimit, desiredHeight);
        const int left = workArea.right - physicalWidth - margin;
        const int top = workArea.bottom - physicalHeight - margin;
        const auto position = AppWindow().Position();
        const auto size = AppWindow().Size();
        if (position.X != left || position.Y != top || size.Width != physicalWidth || size.Height != physicalHeight)
            AppWindow().MoveAndResize({left, top, physicalWidth, physicalHeight});
    }

    void QuickSettingsWindow::SetTheme(ElementTheme theme)
    {
        Root().RequestedTheme(theme);
        UpdateTheme();
    }

    void QuickSettingsWindow::UpdateTheme()
    {
        const BOOL dark = Root().ActualTheme() == ElementTheme::Dark;
        ThemeIcon().Glyph(dark ? L"\uE706" : L"\uE708");
        const hstring action = dark ? L"切换到浅色模式" : L"切换到深色模式";
        Automation::AutomationProperties::SetName(ThemeButton(), action);
        ToolTipService::SetToolTip(ThemeButton(), box_value(action));
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }

    void QuickSettingsWindow::BatteryClicked(IInspectable const&, RoutedEventArgs const&)
    {
        batteryDetails = BatteryToggle().IsChecked().GetBoolean();
        BatteryCard().Visibility(batteryDetails ? Visibility::Visible : Visibility::Collapsed);
        BatteryChevron().Glyph(batteryDetails ? L"\uE70E" : L"\uE70D");
        if (batteryDetails)
        {
            if (Readings().Visibility() != Visibility::Visible)
                BatteryStatus().Text(L"正在读取电池详情…");
            Scroller().ChangeView(nullptr, 0.0, nullptr, true);
        }
        FitPanel();
        ReadSnapshot();
    }

    void QuickSettingsWindow::DetailClicked(IInspectable const&, RoutedEventArgs const&)
    {
        detailed = !detailed;
        MonitorModeChevron().Angle(detailed ? 180 : 0);
        MonitorModeLabel().Text(detailed ? L"简洁模式" : L"详细模式");
        Automation::AutomationProperties::SetName(MonitorModeButton(), detailed ? L"收起简洁模式" : L"展开详细模式");
        const auto visibility = detailed ? Visibility::Visible : Visibility::Collapsed;
        CpuChart().Visibility(visibility);
        MemoryChart().Visibility(visibility);
        CpuDetails().Visibility(visibility);
        MemoryDetails().Visibility(visibility);
        NetworkChart().Visibility(visibility);
        NetworkDetails().Visibility(visibility);
        SystemCard().Visibility(visibility);
        ReadSnapshot();
        FitPanel();
        DrawCharts();
    }

    void QuickSettingsWindow::PlotSizeChanged(IInspectable const&, SizeChangedEventArgs const&)
    {
        if (detailed && NetworkPlot() && CpuPlot() && MemoryPlot() && UploadArea())
            DrawCharts();
    }

    void QuickSettingsWindow::UpdateGauges()
    {
        if (CpuFill() && CpuBar())
            CpuFill().Width(CpuBar().ActualWidth() * std::clamp(cpuPercent, 0.0, 100.0) / 100);
        if (MemoryFill() && MemoryBar())
            MemoryFill().Width(MemoryBar().ActualWidth() * std::clamp(memoryPercent, 0.0, 100.0) / 100);
    }

    void QuickSettingsWindow::GaugeSizeChanged(IInspectable const&, SizeChangedEventArgs const&)
    {
        UpdateGauges();
    }

    void QuickSettingsWindow::ThemeClicked(IInspectable const&, RoutedEventArgs const&)
    {
        SetTheme(Root().ActualTheme() == ElementTheme::Dark ? ElementTheme::Light : ElementTheme::Dark);
    }

    void QuickSettingsWindow::Report(hstring const& message, bool error)
    {
        Status().Message(message);
        Status().Severity(error ? InfoBarSeverity::Error : InfoBarSeverity::Success);
        Status().IsOpen(true);
        FitPanel();
    }

    void QuickSettingsWindow::RenderDisplay(std::optional<system::DisplayState> state, bool force)
    {
        if (!force && ((!state && !display) ||
            (state && display && display->device == state->device && display->current == state->current &&
             display->modes == state->modes && display->scale.has_value() == state->scale.has_value() &&
             (!state->scale || (state->scale->current == display->scale->current &&
                                state->scale->options == display->scale->options)))))
        {
            if (!state)
            {
                DisplayValue().Text(L"显示模式不可用");
                DisplayValue().Visibility(Visibility::Visible);
            }
            return;
        }

        display = std::move(state);
        updatingDisplay = true;
        resolutions.clear();
        refreshModes.clear();
        scales.clear();
        ResolutionBox().Items().Clear();
        RefreshBox().Items().Clear();
        ScaleBox().Items().Clear();
        if (display)
        {
            const auto current = display->current;
            for (const auto mode : display->modes)
            {
                if (resolutions.empty() || resolutions.back().width != mode.width || resolutions.back().height != mode.height)
                {
                    resolutions.push_back(mode);
                    ResolutionBox().Items().Append(box_value(hstring(std::format(L"{} × {}", mode.width, mode.height))));
                    if (mode.width == current.width && mode.height == current.height)
                        ResolutionBox().SelectedIndex(static_cast<int>(resolutions.size() - 1));
                }
                if (mode.width == current.width && mode.height == current.height)
                    refreshModes.push_back(mode);
            }
            std::reverse(refreshModes.begin(), refreshModes.end());
            for (size_t index = 0; index < refreshModes.size(); ++index)
            {
                const auto mode = refreshModes[index];
                RefreshBox().Items().Append(box_value(hstring(std::format(L"{} Hz", mode.hertz))));
                if (mode == current) RefreshBox().SelectedIndex(static_cast<int>(index));
            }
            if (display->scale)
            {
                scales = display->scale->options;
                for (size_t index = 0; index < scales.size(); ++index)
                {
                    ScaleBox().Items().Append(box_value(hstring(std::format(L"{}%", scales[index]))));
                    if (scales[index] == display->scale->current) ScaleBox().SelectedIndex(static_cast<int>(index));
                }
            }
        }
        DisplayValue().Text(display ? L"" : L"显示模式不可用");
        DisplayValue().Visibility(display ? Visibility::Collapsed : Visibility::Visible);
        updatingDisplay = false;
        ResolutionBox().IsEnabled(!rollback && resolutions.size() > 1);
        RefreshBox().IsEnabled(!rollback && refreshModes.size() > 1);
        ScaleBox().IsEnabled(!rollback && scales.size() > 1);
        RenderPrimaryDisplay();
    }

    void QuickSettingsWindow::RenderPrimaryDisplay()
    {
        auto mode = display ? std::format(L"{} × {} · {} Hz", display->current.width,
            display->current.height, display->current.hertz) : std::wstring(unknown);
        if (screenBrightness)
            mode += std::format(L" · 亮度 {}%", *screenBrightness);
        PrimaryDisplayValue().Text(hstring(mode));
    }

    void QuickSettingsWindow::ResolutionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        const auto index = ResolutionBox().SelectedIndex();
        if (updatingDisplay || !display || index < 0 || static_cast<size_t>(index) >= resolutions.size()) return;
        const auto resolution = resolutions[index];
        auto mode = std::find(display->modes.begin(), display->modes.end(),
            system::DisplayMode{resolution.width, resolution.height, display->current.hertz});
        Preview(mode == display->modes.end() ? resolution : *mode, std::nullopt);
    }

    void QuickSettingsWindow::RefreshChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        const auto index = RefreshBox().SelectedIndex();
        if (!updatingDisplay && index >= 0 && static_cast<size_t>(index) < refreshModes.size())
            Preview(refreshModes[index], std::nullopt);
    }

    void QuickSettingsWindow::ScaleChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        const auto index = ScaleBox().SelectedIndex();
        if (!updatingDisplay && index >= 0 && static_cast<size_t>(index) < scales.size())
            Preview(std::nullopt, scales[index]);
    }

    void QuickSettingsWindow::Preview(std::optional<system::DisplayMode> mode, std::optional<int> scale)
    {
        if (rollback || !display) return;
        const auto previous = *display;
        auto current = system::ReadDisplay();
        if ((mode && previous.current == *mode) ||
            (scale && (!previous.scale || previous.scale->current == *scale))) return;

        if (!current || current->device != previous.device || current->current != previous.current ||
            (scale && (!current->scale || current->scale->current != previous.scale->current)))
        {
            RenderDisplay(std::move(current), true);
            Report(L"屏幕状态已改变，请重试。", true);
            return;
        }

        if (mode)
            rollback = [previous] { return system::RestoreDisplayMode(previous.device, previous.current); };
        else if (scale)
            rollback = [previous] { return system::SetDisplayScale(previous.device, previous.scale->current); };
        else return;
        const long result = mode ? system::SetDisplayMode(previous.device, *mode) :
            system::SetDisplayScale(previous.device, *scale);
        current = system::ReadDisplay();
        if (result != 0 || !current || current->device != previous.device ||
            (mode && current->current != *mode) ||
            (scale && (!current->scale || current->scale->current != *scale)))
        {
            CompletePreview(false);
            Report(hstring(std::format(L"无法应用显示设置（{}）。", result)), true);
            return;
        }

        RenderDisplay(std::move(current));
        deadline = std::chrono::steady_clock::now() + 15s;
        Confirmation().Message(L"15 秒后恢复");
        Confirmation().IsOpen(true);
        confirm.Start();
        FitPanel();
    }

    void QuickSettingsWindow::CompletePreview(bool keep)
    {
        if (!rollback) return;
        confirm.Stop();
        auto restore = std::exchange(rollback, {});
        const long result = keep ? 0 : restore();
        Confirmation().IsOpen(false);
        auto current = system::ReadDisplay();
        RenderDisplay(std::move(current), true);
        if (result != 0) Report(hstring(std::format(L"无法恢复显示设置（{}）。", result)), true);
        FitPanel();
    }

    void QuickSettingsWindow::KeepClicked(IInspectable const&, RoutedEventArgs const&)
    {
        CompletePreview(true);
    }

    void QuickSettingsWindow::RestoreClicked(IInspectable const&, RoutedEventArgs const&)
    {
        CompletePreview(false);
    }

    void QuickSettingsWindow::KeepAwakeClicked(IInspectable const&, RoutedEventArgs const&)
    {
        if (keepAwakeRequest)
        {
            PowerClearRequest(keepAwakeRequest.get(), PowerRequestDisplayRequired);
            PowerClearRequest(keepAwakeRequest.get(), PowerRequestSystemRequired);
            keepAwakeRequest.close();
            return;
        }

        REASON_CONTEXT reason{};
        reason.Version = POWER_REQUEST_CONTEXT_VERSION;
        reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        wchar_t description[] = L"Erhai 控制中心：屏幕常亮";
        reason.Reason.SimpleReasonString = description;
        HANDLE request = PowerCreateRequest(&reason);
        if (request != INVALID_HANDLE_VALUE)
        {
            winrt::handle candidate{request};
            if (PowerSetRequest(candidate.get(), PowerRequestDisplayRequired))
            {
                if (PowerSetRequest(candidate.get(), PowerRequestSystemRequired))
                {
                    keepAwakeRequest = std::move(candidate);
                    return;
                }
                PowerClearRequest(candidate.get(), PowerRequestDisplayRequired);
            }
        }
        KeepAwakeButton().IsChecked(box_value(false).as<IReference<bool>>());
        Report(L"无法启用屏幕常亮。", true);
    }

    void QuickSettingsWindow::LaunchShortcut(wchar_t const* uri, wchar_t const* error)
    {
        HidePanel();
        if (!DispatcherQueue().TryEnqueue([weak = get_weak(), uri, error] {
            if (auto self = weak.get())
            {
                auto result = ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
                if (reinterpret_cast<INT_PTR>(result) <= 32)
                {
                    self->ShowPanel(self->workArea);
                    self->Report(error, true);
                }
            }
        }))
        {
            ShowPanel(workArea);
            Report(error, true);
        }
    }

    void QuickSettingsWindow::CaptureClicked(IInspectable const&, RoutedEventArgs const&)
    {
        LaunchShortcut(L"ms-screenclip:", L"无法打开 Windows 截图工具。");
    }

    bool QuickSettingsWindow::ClearEyeComfort()
    {
        if (!eyeComfortActive)
            return true;

        MAGCOLOREFFECT current{};
        auto reset = normalColor;
        if (!MagGetFullscreenColorEffect(&current) ||
            (SameColorEffect(current, warmColor) && !MagSetFullscreenColorEffect(&reset)))
            return false;

        eyeComfortActive = false;
        MagUninitialize();
        return true;
    }

    void QuickSettingsWindow::EyeComfortClicked(IInspectable const&, RoutedEventArgs const&)
    {
        if (eyeComfortActive)
        {
            if (!ClearEyeComfort())
            {
                EyeComfortButton().IsChecked(box_value(true).as<IReference<bool>>());
                Report(L"无法关闭护眼色温。", true);
            }
            return;
        }

        wchar_t const* message = L"当前桌面无法开启护眼色温。";
        if (MagInitialize())
        {
            MAGCOLOREFFECT current{};
            auto effect = warmColor;
            if (MagGetFullscreenColorEffect(&current))
            {
                if (!SameColorEffect(current, normalColor))
                    message = L"当前已有全屏颜色滤镜。";
                else if (MagSetFullscreenColorEffect(&effect))
                {
                    eyeComfortActive = true;
                    return;
                }
            }
            MagUninitialize();
        }
        EyeComfortButton().IsChecked(box_value(false).as<IReference<bool>>());
        Report(message, true);
    }

    void QuickSettingsWindow::RenderTorch(hardware::Result<hardware::TorchState> const& reading)
    {
        updatingTorch = true;
        torch = reading ? std::optional(*reading) : std::nullopt;
        const bool lit = torch && torch->lit;
        auto toggle = TorchToggle();
        if (toggle.IsOn() != lit) toggle.IsOn(lit);
        const bool canToggle = !switchingTorch && torch && (torch->canTurnOn() || (torch->available && lit));
        if (toggle.IsEnabled() != canToggle) toggle.IsEnabled(canToggle);
        TorchSlider().IsEnabled(!switchingTorch && torch && torch->canAdjust());
        if (!lit)
        {
            pendingTorchMilliamps.reset();
            dim.Stop();
        }
        if (torch && torch->maxMilliamps >= hardware::kTorchMinimumMilliamps)
        {
            const auto rawMaximum = std::min(torch->maxMilliamps, hardware::kTorchMaximumMilliamps);
            const auto maximum = rawMaximum - rawMaximum % hardware::kTorchStepMilliamps;
            if (TorchSlider().Maximum() != maximum) TorchSlider().Maximum(maximum);
            torchMilliamps = std::clamp(lit ? torch->milliamps : torchMilliamps,
                hardware::kTorchMinimumMilliamps, maximum);
        }
        if (!pendingTorchMilliamps && TorchSlider().Value() != torchMilliamps)
            TorchSlider().Value(torchMilliamps);
        TorchBadge().Opacity(lit ? 1.0 : 0.72);
        updatingTorch = false;
    }

    void QuickSettingsWindow::TorchToggled(IInspectable const&, RoutedEventArgs const&)
    {
        if (updatingTorch || switchingTorch || !torch) return;
        dim.Stop();
        pendingTorchMilliamps.reset();
        const bool on = TorchToggle().IsOn();
        if (writing)
        {
            pendingTorchPower = on;
            switchingTorch = true;
            TorchToggle().IsEnabled(false);
            TorchSlider().IsEnabled(false);
            return;
        }
        WriteTorch(on, torchMilliamps);
    }

    void QuickSettingsWindow::TorchLevelChanged(IInspectable const&, RangeBaseValueChangedEventArgs const& args)
    {
        if (updatingTorch || switchingTorch || !torch || !torch->canAdjust()) return;
        pendingTorchMilliamps = static_cast<std::uint32_t>(std::lround(args.NewValue()));
        if (!writing && !dim.IsRunning()) dim.Start();
    }

    fire_and_forget QuickSettingsWindow::WriteTorch(bool on, std::uint32_t milliamps, bool adjustOnly)
    {
        auto self = get_strong();
        if (!torch || writing) co_return;
        if (adjustOnly && torch->lit && torch->milliamps == milliamps && !torch->remainingSeconds)
            co_return;
        writing = true;
        switchingTorch = !adjustOnly;
        ++torchRevision;
        if (switchingTorch)
        {
            TorchToggle().IsEnabled(false);
            TorchSlider().IsEnabled(false);
        }
        const apartment_context ui;
        co_await resume_background();
        auto result = hardware.SetTorch({on, on ? milliamps : 0u, 0, adjustOnly});
        auto readback = result ? result : hardware.ReadTorch();
        co_await ui;
        writing = false;
        if (auto power = std::exchange(pendingTorchPower, std::nullopt))
        {
            if (readback) torch = *readback;
            WriteTorch(*power, torchMilliamps);
            co_return;
        }
        switchingTorch = false;
        RenderTorch(readback);
        if (pendingTorchMilliamps && torch && torch->canAdjust()) dim.Start();
        if (!result) Report(L"手电筒操作失败，已重新读取状态。", true);
    }

    void QuickSettingsWindow::RenderMetrics(hardware::Result<hardware::SystemMetrics> const& reading,
                                            system::MonitorDetails const& details)
    {
        const auto cpu = reading ? reading->cpu : std::nullopt;
        const auto memory = reading ? reading->memory : std::nullopt;
        const auto network = reading ? reading->network : std::nullopt;
        CpuPercent().Text(hstring(Percent(cpu ? std::optional(cpu->usagePercent) : std::nullopt)));
        CpuTemperature().Text(details.cpuTemperature ?
            hstring(std::format(L"{:.0f} °C", *details.cpuTemperature)) : hstring(unknown));
        cpuPercent = cpu ? cpu->usagePercent : 0;
        MemoryPercent().Text(hstring(Percent(memory ? std::optional(memory->usagePercent) : std::nullopt)));
        MemoryUsage().Text(memory ? hstring(std::format(L"{} / {}", MemorySize(memory->usedBytes, L"GB"),
            MemorySize(memory->totalBytes, L"GB"))) : hstring(unknown));
        memoryPercent = memory ? memory->usagePercent : 0;
        UpdateGauges();
        const auto down = network ? network->downloadBytesPerSecond : std::nullopt;
        const auto up = network ? network->uploadBytesPerSecond : std::nullopt;
        NetworkTitle().Text(network ? hstring(network->wireless ? L"Wi-Fi" : network->name) : hstring(L"网络"));
        DownloadRate().Text(hstring(Rate(down)));
        UploadRate().Text(hstring(Rate(up)));
        AddSample(cpuHistory, cpu ? std::optional(cpu->usagePercent) : std::nullopt);
        AddSample(memoryHistory, memory ? std::optional(memory->usagePercent) : std::nullopt);
        if (network && network->interfaceId != adapter)
        {
            adapter = network->interfaceId;
            downHistory.clear();
            upHistory.clear();
        }
        AddSample(downHistory, down);
        AddSample(upHistory, up);
        if (!detailed) return;
        CpuDetails().Text(hstring(std::format(L"用户 {} · 系统 {}\n逻辑核心 {}",
            Percent(cpu ? std::optional(cpu->userPercent) : std::nullopt),
            Percent(cpu ? std::optional(cpu->kernelPercent) : std::nullopt),
            details.logicalCores ? std::to_wstring(details.logicalCores) : unknown)));
        MemoryDetails().Text(hstring(std::format(L"可用 {}\n提交 {} / {}",
            MemorySize(memory ? std::optional(memory->availableBytes) : std::nullopt),
            MemorySize(memory ? memory->committedBytes : std::nullopt),
            MemorySize(memory ? memory->commitLimitBytes : std::nullopt))));
        const auto connection = network ? std::format(L"{} · IPv4 {}", network->name,
            network->ipv4Address.value_or(unknown)) : std::wstring(L"接口未知");
        NetworkDetails().Text(hstring(std::format(L"{}\n接口累计  ↓ {}   ↑ {}", connection,
            network ? Bytes(static_cast<double>(network->receivedBytes)) : unknown,
            network ? Bytes(static_cast<double>(network->sentBytes)) : unknown)));
        auto gpu = details.gpuName.empty() ? std::wstring(unknown) : details.gpuName;
        if (details.gpuPercent) gpu += L" · " + Percent(details.gpuPercent);
        GpuName().Text(hstring(gpu));
        screenBrightness = details.brightness;
        RenderPrimaryDisplay();
        Storage().Text(hstring(std::format(L"{} / {}", MemorySize(details.diskUsed), MemorySize(details.diskTotal))));
        Uptime().Text(hstring(std::format(L"{} 小时 {} 分钟", details.uptimeMinutes / 60, details.uptimeMinutes % 60)));
        Build().Text(details.windowsVersion.empty() ? hstring(unknown) : hstring(details.windowsVersion));
        DrawCharts();
    }

    void QuickSettingsWindow::DrawCharts()
    {
        Plot(CpuPlot(), CpuLine(), CpuArea(), cpuHistory, 100);
        Plot(MemoryPlot(), MemoryLine(), MemoryArea(), memoryHistory, 100);
        double peak = 1;
        for (auto const& rate : downHistory) peak = std::max(peak, rate.value_or(0));
        for (auto const& rate : upHistory) peak = std::max(peak, rate.value_or(0));
        Plot(NetworkPlot(), DownloadLine(), DownloadArea(), downHistory, peak);
        Plot(NetworkPlot(), UploadLine(), UploadArea(), upHistory, peak);
    }

    fire_and_forget QuickSettingsWindow::ReadSnapshot()
    {
        auto self = get_strong();
        if (sampling || !visible) co_return;
        sampling = true;
        const bool includeDetails = batteryDetails;
        const bool includeSystem = detailed;
        const bool canReadDisplay = !rollback;
        const auto snapshotRevision = torchRevision;
        const apartment_context ui;
        co_await resume_background();
        auto battery = hardware.ReadBattery(includeDetails);
        auto protocol = battery && battery->charging ? system::ReadChargeProtocol() : std::wstring_view{};
        auto metrics = hardware.ReadSystemMetrics();
        auto torchState = hardware.ReadTorch();
        auto pen = hardware.ReadPen();
        auto keyboard = hardware.ReadKeyboard();
        auto readings = system::ReadMonitorDetails(includeSystem);
        co_await ui;
        sampling = false;
        if (!visible) co_return;

        auto charge = battery && battery->watts ?
            (*battery->watts == 0 ? std::wstring(L"0.0") : std::format(L"{:+.1f}", *battery->watts)) : L"—";
        hstring batteryText = L"电池状态不可用";
        if (battery && battery->percent)
            batteryText = protocol.empty() ? hstring(std::format(L"{}% · {} W", *battery->percent, charge))
                : hstring(std::format(L"{}% · {} · {} W", *battery->percent, protocol, charge));
        BatteryValue().Text(batteryText);
        const bool plugged = battery && (battery->charging || battery->powerLine == hardware::PowerLine::Online);
        const bool onBattery = battery && battery->present && battery->powerLine == hardware::PowerLine::Offline;
        ChargingIcon().Visibility(plugged ? Visibility::Visible : Visibility::Collapsed);
        BatteryIcon().Visibility(!plugged && onBattery ? Visibility::Visible : Visibility::Collapsed);
        Automation::AutomationProperties::SetHelpText(BatteryToggle(),
            plugged ? L"已接通电源" : onBattery ? L"电池供电" : L"电源状态未知");
        if (includeDetails && batteryDetails)
        {
            const auto values = battery ? battery->details : std::nullopt;
            BatteryStatus().Visibility(values ? Visibility::Collapsed : Visibility::Visible);
            Readings().Visibility(values ? Visibility::Visible : Visibility::Collapsed);
            if (values)
            {
                auto capacity = [](auto value) {
                    return value ? hstring(std::format(L"{:.1f} Wh", *value)) : hstring(unknown);
                };
                Voltage().Text(hstring(Decimal(values->voltageVolts, L" V")));
                Temperature().Text(values->temperatureCelsius
                    ? hstring(std::format(L"{:.1f} °C", *values->temperatureCelsius)) : hstring(unknown));
                Cycles().Text(hstring(FormatReading(values->cycleCount, L" 次")));
                Remaining().Text(capacity(values->remainingWh));
                Full().Text(capacity(values->fullWh));
                Design().Text(capacity(values->designWh));
            }
            else BatteryStatus().Text(L"电池详情不可用");
        }
        RenderMetrics(metrics, readings);
        if (!writing && snapshotRevision == torchRevision) RenderTorch(torchState);
        if (canReadDisplay && !rollback && !ResolutionBox().IsDropDownOpen() &&
            !RefreshBox().IsDropDownOpen() && !ScaleBox().IsDropDownOpen())
            RenderDisplay(system::ReadDisplay());
        PenValue().Text(!pen || !pen->ready ? hstring(L"状态未就绪") : !pen->docked ? hstring(L"未吸附") :
            hstring(std::format(L"已吸附 · 电量{}{}", pen->batteryPercent ? L" " : L"",
                FormatReading(pen->batteryPercent, L"%"))));
        KeyboardValue().Text(hstring(KeyboardText(keyboard)));
        FitPanel();
    }
}
