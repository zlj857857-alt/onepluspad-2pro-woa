#include "SystemControls.h"
#include "Hardware/ErhaiHardware.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <string_view>
#include <unordered_map>

namespace Erhai::System
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        constexpr std::array scalePercentages{100,125,150,175,200,225,250,300,350,400,450,500};

        class Apartment
        {
        public:
            Apartment() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
            ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
        private:
            HRESULT result;
        };

        class Bstr
        {
        public:
            explicit Bstr(wchar_t const* value) : handle(SysAllocString(value)) {}
            ~Bstr() { SysFreeString(handle); }
            operator BSTR() const { return handle; }
        private:
            BSTR handle;
        };

        struct Variant
        {
            VARIANT value{};
            ~Variant() { VariantClear(&value); }
        };

        ComPtr<IWbemServices> Connect(wchar_t const* scope)
        {
            ComPtr<IWbemLocator> locator;
            if (FAILED(CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(locator.GetAddressOf()))))
                return {};

            ComPtr<IWbemServices> services;
            if (FAILED(locator->ConnectServer(Bstr(scope), nullptr, nullptr, nullptr,
                WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, services.GetAddressOf())))
                return {};

            if (FAILED(CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)))
                return {};
            return services;
        }

        ComPtr<IEnumWbemClassObject> Query(IWbemServices& services, wchar_t const* query)
        {
            ComPtr<IEnumWbemClassObject> rows;
            if (FAILED(services.ExecQuery(Bstr(L"WQL"), Bstr(query),
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.GetAddressOf())))
                return {};
            return rows;
        }

        ComPtr<IWbemClassObject> Next(IEnumWbemClassObject* rows)
        {
            ComPtr<IWbemClassObject> row;
            ULONG count{};
            if (rows && SUCCEEDED(rows->Next(1500, 1, row.GetAddressOf(), &count)) && count)
                return row;
            return {};
        }

        std::wstring PropertyString(IWbemClassObject& row, wchar_t const* name)
        {
            Variant property;
            if (SUCCEEDED(row.Get(name, 0, &property.value, nullptr, nullptr)) &&
                property.value.vt == VT_BSTR && property.value.bstrVal)
                return property.value.bstrVal;
            return {};
        }

        std::optional<double> PropertyNumber(IWbemClassObject& row, wchar_t const* name)
        {
            Variant property, number;
            if (SUCCEEDED(row.Get(name, 0, &property.value, nullptr, nullptr)) &&
                (property.value.vt != VT_NULL && property.value.vt != VT_EMPTY) &&
                SUCCEEDED(VariantChangeType(&number.value, &property.value, 0, VT_R8)) &&
                std::isfinite(number.value.dblVal))
                return number.value.dblVal;
            return std::nullopt;
        }

        std::wstring WindowsVersion()
        {
            constexpr auto key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
            auto readString = [key](wchar_t const* name)
            {
                wchar_t data[128]{};
                DWORD bytes = sizeof(data);
                if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, data, &bytes) == ERROR_SUCCESS)
                    return std::wstring(data);
                return std::wstring{};
            };
            auto build = readString(L"CurrentBuildNumber");
            auto release = readString(L"DisplayVersion");
            DWORD revision{}, bytes = sizeof(revision);
            if (build.empty()) return {};
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"UBR", RRF_RT_REG_DWORD, nullptr, &revision, &bytes) == ERROR_SUCCESS)
                build += L"." + std::to_wstring(revision);
            return L"Windows 11" + (release.empty() ? L"" : L" " + release) + L" · " + build;
        }

        std::optional<DEVMODEW> GetMode(std::wstring const& device, DWORD index)
        {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsExW(device.c_str(), index, &mode, 0))
                return mode;
            return std::nullopt;
        }

        DisplayMode Describe(DEVMODEW const& mode)
        {
            return {mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency};
        }

        LONG ChangeMode(std::wstring const& device, DisplayMode requested, DWORD flags)
        {
            auto mode = GetMode(device, ENUM_CURRENT_SETTINGS);
            if (!mode) return DISP_CHANGE_BADPARAM;
            mode->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
            mode->dmPelsWidth = requested.width;
            mode->dmPelsHeight = requested.height;
            mode->dmDisplayFrequency = requested.hertz;
            return ChangeDisplaySettingsExW(device.c_str(), &*mode, nullptr, flags, nullptr);
        }

        template<typename Request>
        Request DisplayRequest(DISPLAYCONFIG_PATH_SOURCE_INFO const& source, DISPLAYCONFIG_DEVICE_INFO_TYPE type)
        {
            Request request{};
            request.header = {type, sizeof(Request), source.adapterId, source.id};
            return request;
        }

        std::optional<DISPLAYCONFIG_PATH_SOURCE_INFO> GetSource(std::wstring const& device)
        {
            for (int attempt = 0; attempt < 3; ++attempt)
            {
                UINT32 pathCount{}, modeCount{};
                if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
                    return std::nullopt;
                std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
                std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
                auto result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                    &modeCount, modes.data(), nullptr);
                if (result == ERROR_INSUFFICIENT_BUFFER) continue;
                if (result != ERROR_SUCCESS) return std::nullopt;
                paths.resize(pathCount);
                for (auto const& path : paths)
                {
                    auto name = DisplayRequest<DISPLAYCONFIG_SOURCE_DEVICE_NAME>(
                        path.sourceInfo, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME);
                    if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS &&
                        _wcsicmp(name.viewGdiDeviceName, device.c_str()) == 0)
                        return path.sourceInfo;
                }
                break;
            }
            return std::nullopt;
        }

        struct ScaleQuery
        {
            DISPLAYCONFIG_DEVICE_INFO_HEADER header;
            int minRelative;
            int currentRelative;
            int maxRelative;
        };

        struct ScaleSetting
        {
            DISPLAYCONFIG_DEVICE_INFO_HEADER header;
            int relative;
        };

        std::optional<ScaleQuery> QueryScale(DISPLAYCONFIG_PATH_SOURCE_INFO const& source)
        {
            auto request = DisplayRequest<ScaleQuery>(source, static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3));
            if (DisplayConfigGetDeviceInfo(&request.header) != ERROR_SUCCESS ||
                request.minRelative > 0 || request.minRelative < -11 ||
                request.maxRelative < 0 || request.maxRelative >= 12 + request.minRelative ||
                request.currentRelative < request.minRelative || request.currentRelative > request.maxRelative)
                return std::nullopt;
            return request;
        }

        ComPtr<IAudioEndpointVolume> Endpoint()
        {
            ComPtr<IMMDeviceEnumerator> enumerator;
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(enumerator.GetAddressOf()))))
                return {};
            ComPtr<IMMDevice> device;
            if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, device.GetAddressOf())))
                return {};
            ComPtr<IAudioEndpointVolume> endpoint;
            if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER,
                nullptr, reinterpret_cast<void**>(endpoint.GetAddressOf()))))
                return {};
            return endpoint;
        }

        void JsonString(std::ostream& out, std::wstring_view value)
        {
            std::string utf8;
            if (!value.empty())
            {
                const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                    static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
                utf8.resize(size);
                if (size) WideCharToMultiByte(CP_UTF8, 0, value.data(),
                    static_cast<int>(value.size()), utf8.data(), size, nullptr, nullptr);
            }
            out << '"';
            for (unsigned char ch : utf8)
            {
                if (ch == '"' || ch == '\\') out << '\\' << ch;
                else if (ch < 0x20)
                {
                    constexpr char hex[] = "0123456789abcdef";
                    out << "\\u00" << hex[ch >> 4] << hex[ch & 0xf];
                }
                else out << ch;
            }
            out << '"';
        }

        void WriteRows(std::ostream& out, IWbemServices* services, wchar_t const* query,
            std::initializer_list<char const*> fields)
        {
            auto rows = services ? Query(*services, query) : ComPtr<IEnumWbemClassObject>{};
            if (!rows)
            {
                out << "null";
                return;
            }
            out << '[';
            bool firstRow = true;
            while (auto row = Next(rows.Get()))
            {
                if (!firstRow) out << ',';
                firstRow = false;
                out << '{';
                bool firstField = true;
                for (auto field : fields)
                {
                    if (!firstField) out << ',';
                    firstField = false;
                    out << '"' << field << "\":";
                    auto length = strlen(field);
                    std::wstring name(field, field + length);
                    Variant property;
                    if (SUCCEEDED(row->Get(name.c_str(), 0, &property.value, nullptr, nullptr)) &&
                        property.value.vt == VT_BSTR && property.value.bstrVal)
                        JsonString(out, property.value.bstrVal);
                    else
                        out << "null";
                }
                out << '}';
            }
            out << ']';
        }

        template<typename Value>
        void WriteOptional(std::ostream& out, std::optional<Value> const& value)
        {
            if (value) out << *value;
            else out << "null";
        }

        template<typename Value, typename Write>
        void WriteReading(std::ostream& out, Hardware::Result<Value> const& value, Write write)
        {
            if (value)
            {
                write(*value);
                return;
            }
            out << "{\"Error\":";
            JsonString(out, Hardware::HardwareErrorCodeName(value.error.code));
            out << ",\"Win32Error\":" << value.error.win32Error << '}';
        }

        void WriteHardware(std::ostream& out)
        {
            Hardware::ErhaiHardware hardware;
            out << std::boolalpha << ",\n  \"Battery\":";
            WriteReading(out, hardware.ReadBattery(true), [&](auto const& battery)
            {
                out << "{\"Present\":" << battery.present << ",\"Percent\":";
                WriteOptional(out, battery.percent);
                out << ",\"Charging\":" << battery.charging << ",\"PowerLine\":";
                auto line = battery.powerLine;
                JsonString(out, line == Hardware::PowerLine::Online ? L"Online" :
                    line == Hardware::PowerLine::Offline ? L"Offline" : L"Unknown");
                out << ",\"Watts\":";
                WriteOptional(out, battery.watts);
                out << ",\"Details\":";
                if (battery.details)
                {
                    auto const& details = *battery.details;
                    out << "{\"VoltageVolts\":";
                    WriteOptional(out, details.voltageVolts);
                    out << ",\"TemperatureCelsius\":";
                    WriteOptional(out, details.temperatureCelsius);
                    out << ",\"CycleCount\":";
                    WriteOptional(out, details.cycleCount);
                    out << ",\"RemainingWh\":";
                    WriteOptional(out, details.remainingWh);
                    out << ",\"FullWh\":";
                    WriteOptional(out, details.fullWh);
                    out << ",\"DesignWh\":";
                    WriteOptional(out, details.designWh);
                    out << '}';
                }
                else out << "null";
                if (battery.detailError)
                {
                    out << ",\"DetailError\":";
                    JsonString(out, Hardware::HardwareErrorCodeName(battery.detailError.code));
                    out << ",\"DetailWin32Error\":" << battery.detailError.win32Error;
                }
                out << '}';
            });
            out << ",\n  \"Torch\":";
            WriteReading(out, hardware.ReadTorch(), [&](auto const& torch)
            {
                out << "{\"Available\":" << torch.available << ",\"Lit\":" << torch.lit
                    << ",\"Milliamps\":" << torch.milliamps << ",\"MaxMilliamps\":" << torch.maxMilliamps
                    << ",\"RemainingSeconds\":" << torch.remainingSeconds << ",\"Faults\":" << torch.faults << '}';
            });
            out << ",\n  \"Pen\":";
            WriteReading(out, hardware.ReadPen(), [&](auto const& pen)
            {
                out << "{\"Ready\":" << pen.ready << ",\"Docked\":" << pen.docked << ",\"Percent\":";
                WriteOptional(out, pen.batteryPercent);
                out << ",\"Stage\":" << pen.stage << ",\"ChargeStatus\":" << pen.chargeStatus << '}';
            });
            out << ",\n  \"Keyboard\":";
            WriteReading(out, hardware.ReadKeyboard(), [&](auto const& keyboard)
            {
                out << "{\"Connected\":";
                WriteOptional(out, keyboard.connected);
                out << ",\"SummaryAvailable\":" << keyboard.summaryAvailable
                    << ",\"RawState\":" << keyboard.rawState << '}';
            });
        }
    }

    std::optional<DisplayState> ReadDisplay()
    {
        for (DWORD index = 0; ; ++index)
        {
            DISPLAY_DEVICEW display{};
            display.cb = sizeof(display);
            if (!EnumDisplayDevicesW(nullptr, index, &display, 0)) return std::nullopt;
            constexpr auto required = DISPLAY_DEVICE_PRIMARY_DEVICE | DISPLAY_DEVICE_ATTACHED_TO_DESKTOP;
            if ((display.StateFlags & required) != required) continue;

            DisplayState state;
            state.device = display.DeviceName;
            const auto current = GetMode(state.device, ENUM_CURRENT_SETTINGS);
            if (!current || !current->dmPelsWidth || !current->dmPelsHeight) return std::nullopt;

            state.current = Describe(*current);
            state.modes.push_back(state.current);
            for (DWORD modeIndex = 0; auto candidate = GetMode(state.device, modeIndex); ++modeIndex)
            {
                if (candidate->dmBitsPerPel == current->dmBitsPerPel &&
                    candidate->dmDisplayOrientation == current->dmDisplayOrientation &&
                    candidate->dmDisplayFlags == current->dmDisplayFlags && candidate->dmDisplayFrequency > 1)
                    state.modes.push_back(Describe(*candidate));
            }
            std::sort(state.modes.begin(), state.modes.end(), std::greater{});
            state.modes.erase(std::unique(state.modes.begin(), state.modes.end()), state.modes.end());

            if (const auto source = GetSource(state.device))
            {
                if (const auto scale = QueryScale(*source))
                {
                    const int recommended = -scale->minRelative;
                    state.scale = DisplayScale{ scalePercentages[recommended + scale->currentRelative],
                        {scalePercentages.begin(), scalePercentages.begin() + recommended + scale->maxRelative + 1} };
                }
            }
            return state;
        }
    }

    long ValidateDisplayMode(std::wstring const& device, DisplayMode mode)
    {
        return ChangeMode(device, mode, CDS_TEST);
    }

    long SetDisplayMode(std::wstring const& device, DisplayMode mode)
    {
        auto result = ValidateDisplayMode(device, mode);
        return result == DISP_CHANGE_SUCCESSFUL ? ChangeMode(device, mode, 0) : result;
    }

    long RestoreDisplayMode(std::wstring const& device, DisplayMode mode)
    {
        return ChangeMode(device, mode, CDS_RESET);
    }

    long SetDisplayScale(std::wstring const& device, int percent)
    {
        const auto source = GetSource(device);
        if (!source) return ERROR_NOT_FOUND;
        const auto scale = QueryScale(*source);
        if (!scale) return ERROR_NOT_SUPPORTED;
        const auto first = scalePercentages.begin();
        const auto end = first + scale->maxRelative - scale->minRelative + 1;
        const auto found = std::find(first, end, percent);
        if (found == end) return ERROR_INVALID_PARAMETER;
        auto request = DisplayRequest<ScaleSetting>(*source, static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4));
        request.relative = static_cast<int>(found - first) + scale->minRelative;
        return DisplayConfigSetDeviceInfo(&request.header);
    }

    std::optional<int> ReadBrightness()
    {
        Apartment apartment;
        auto services = Connect(L"ROOT\\WMI");
        if (!services) return std::nullopt;
        auto rows = Query(*services.Get(), L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active = TRUE");
        auto row = Next(rows.Get());
        Variant brightness;
        if (row && SUCCEEDED(row->Get(L"CurrentBrightness", 0, &brightness.value, nullptr, nullptr)) &&
            brightness.value.vt == VT_UI1 && brightness.value.bVal <= 100)
            return brightness.value.bVal;
        return std::nullopt;
    }

    bool SetBrightness(int percent)
    {
        Apartment apartment;
        auto services = Connect(L"ROOT\\WMI");
        if (!services || percent < 0 || percent > 100) return false;
        auto rows = Query(*services.Get(), L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active = TRUE");
        auto row = Next(rows.Get());
        Variant path;
        if (!row || FAILED(row->Get(L"__PATH", 0, &path.value, nullptr, nullptr)) || path.value.vt != VT_BSTR)
            return false;
        ComPtr<IWbemClassObject> type, signature, input, output;
        Bstr method(L"WmiSetBrightness");
        if (FAILED(services->GetObject(Bstr(L"WmiMonitorBrightnessMethods"), 0, nullptr,
            type.GetAddressOf(), nullptr)) ||
            FAILED(type->GetMethod(method, 0, signature.GetAddressOf(), nullptr)) ||
            FAILED(signature->SpawnInstance(0, input.GetAddressOf())))
            return false;
        Variant timeout, value;
        timeout.value.vt = VT_I4;
        timeout.value.lVal = 0;
        value.value.vt = VT_UI1;
        value.value.bVal = static_cast<BYTE>(percent);
        if (FAILED(input->Put(L"Timeout", 0, &timeout.value, 0)) ||
            FAILED(input->Put(L"Brightness", 0, &value.value, 0)) ||
            FAILED(services->ExecMethod(path.value.bstrVal, method, 0, nullptr,
                input.Get(), output.GetAddressOf(), nullptr)))
            return false;
        Variant result;
        return output && SUCCEEDED(output->Get(L"ReturnValue", 0, &result.value, nullptr, nullptr)) &&
            ((result.value.vt == VT_I4 && result.value.lVal == 0) ||
             (result.value.vt == VT_UI4 && result.value.ulVal == 0));
    }

    std::optional<AudioState> ReadAudio()
    {
        Apartment apartment;
        auto endpoint = Endpoint();
        float volume{};
        BOOL muted{};
        if (!endpoint || FAILED(endpoint->GetMasterVolumeLevelScalar(&volume)) ||
            FAILED(endpoint->GetMute(&muted)))
            return std::nullopt;
        return AudioState{static_cast<int>(std::lround(volume * 100)), muted != FALSE};
    }

    bool SetVolume(int percent)
    {
        Apartment apartment;
        auto endpoint = Endpoint();
        return endpoint && percent >= 0 && percent <= 100 &&
            SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(static_cast<float>(percent) / 100.0f, nullptr));
    }

    bool SetMuted(bool muted)
    {
        Apartment apartment;
        auto endpoint = Endpoint();
        return endpoint && SUCCEEDED(endpoint->SetMute(muted, nullptr));
    }

    MonitorDetails ReadMonitorDetails(bool detailed)
    {
        MonitorDetails details;
        Apartment apartment;
        auto services = Connect(L"ROOT\\CIMV2");
        if (services)
        {
            auto zones = Query(*services.Get(),
                L"SELECT HighPrecisionTemperature FROM Win32_PerfRawData_Counters_ThermalZoneInformation WHERE Name LIKE '%.TZCP'");
            while (auto zone = Next(zones.Get()))
            {
                auto temperature = PropertyNumber(*zone.Get(), L"HighPrecisionTemperature");
                if (temperature && *temperature >= 2332 && *temperature <= 4732)
                {
                    details.cpuTemperature = *temperature / 10.0 - 273.15;
                    break;
                }
            }
        }
        if (!detailed) return details;

        if (services)
        {
            static const auto adapterName = [&]
            {
                auto adapters = Query(*services.Get(), L"SELECT Name FROM Win32_VideoController");
                std::wstring first;
                while (auto adapter = Next(adapters.Get()))
                {
                    auto name = PropertyString(*adapter.Get(), L"Name");
                    if (name.find(L"Adreno") != std::wstring::npos) return name;
                    if (first.empty()) first = std::move(name);
                }
                return first;
            }();
            details.gpuName = adapterName;
            auto counters = Query(*services.Get(),
                L"SELECT Name, UtilizationPercentage FROM Win32_PerfFormattedData_GPUPerformanceCounters_GPUEngine");
            std::unordered_map<std::wstring, double> byEngine;
            while (auto counter = Next(counters.Get()))
            {
                auto name = PropertyString(*counter.Get(), L"Name");
                auto engine = name.find(L"_luid_");
                auto percent = PropertyNumber(*counter.Get(), L"UtilizationPercentage");
                if (engine != std::wstring::npos && percent)
                    byEngine[name.substr(engine)] += *percent;
            }
            for (auto const& [engine, percent] : byEngine)
                details.gpuPercent = std::max(details.gpuPercent.value_or(0), std::clamp(percent, 0.0, 100.0));
        }

        wchar_t windowsDirectory[MAX_PATH]{}, volume[MAX_PATH]{};
        ULARGE_INTEGER total{}, free{};
        if (GetWindowsDirectoryW(windowsDirectory, MAX_PATH) &&
            GetVolumePathNameW(windowsDirectory, volume, MAX_PATH) &&
            GetDiskFreeSpaceExW(volume, nullptr, &total, &free))
        {
            details.diskUsed = total.QuadPart - std::min(total.QuadPart, free.QuadPart);
            details.diskTotal = total.QuadPart;
        }
        details.logicalCores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        details.uptimeMinutes = GetTickCount64() / 60000;
        details.windowsVersion = WindowsVersion();
        details.brightness = ReadBrightness();
        return details;
    }

    std::wstring_view ReadChargeProtocol()
    {
        constexpr auto registryPath = L"SYSTEM\\CurrentControlSet\\Services\\sia9177";
        HKEY key{};
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, registryPath, 0, KEY_READ, &key) != ERROR_SUCCESS)
            return {};

        wchar_t data[1024]{};
        DWORD size = sizeof(data);
        FILETIME updated{};
        const auto read = RegGetValueW(key, nullptr, L"ErhaiChargeDiag", RRF_RT_REG_SZ, nullptr, data, &size);
        const auto timestamp = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr,
            nullptr, nullptr, nullptr, nullptr, nullptr, &updated);
        RegCloseKey(key);
        if (read != ERROR_SUCCESS || timestamp != ERROR_SUCCESS)
            return {};

        FILETIME now{};
        GetSystemTimePreciseAsFileTime(&now);
        const ULARGE_INTEGER sampledAt{updated.dwLowDateTime, updated.dwHighDateTime};
        const ULARGE_INTEGER currentTime{now.dwLowDateTime, now.dwHighDateTime};
        if (currentTime.QuadPart < sampledAt.QuadPart ||
            currentTime.QuadPart - sampledAt.QuadPart > 100'000'000)
            return {};

        std::wstring_view snapshot(data);
        if (!snapshot.starts_with(L"ADSP ") || snapshot.find(L" on=1 ") == snapshot.npos)
            return {};
        if (snapshot.find(L" deliv=1 ") != snapshot.npos)
        {
            if (snapshot.find(L" | MODEL path=SuperVOOC ") != snapshot.npos) return L"SVOOC";
            if (snapshot.find(L" | MODEL path=PPS ") != snapshot.npos) return L"PPS";
        }
        const auto voltageField = snapshot.find(L" vbus=");
        if (voltageField != std::wstring_view::npos)
        {
            unsigned voltage{};
            if (swscanf_s(data + voltageField, L" vbus=%u", &voltage) == 1 && voltage >= 7000 && voltage <= 10500)
            {
                if (snapshot.find(L" | MODEL path=Fixed9 ") != snapshot.npos) return L"PD";
                if (snapshot.find(L" | MODEL path=Qc9 ") != snapshot.npos) return L"QC";
            }
        }
        return {};
    }

    bool ExportDiagnostics(std::filesystem::path const& destination)
    {
        std::ofstream out(destination, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        char stamp[32]{};
        sprintf_s(stamp, "%04u-%02u-%02uT%02u:%02u:%02uZ", utc.wYear, utc.wMonth,
            utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
#if defined(_M_ARM64)
        constexpr auto architecture = "ARM64";
#else
        constexpr auto architecture = "x64";
#endif
        Apartment apartment;
        auto services = Connect(L"ROOT\\CIMV2");
        out << "{\n  \"Version\":\"0.5.6-native\",\n  \"TimestampUtc\":\"" << stamp
            << "\",\n  \"Architecture\":\"" << architecture << "\",\n  \"Windows\":";
        WriteRows(out, services.Get(), L"SELECT Version, BuildNumber FROM Win32_OperatingSystem",
            {"Version", "BuildNumber"});
        out << ",\n  \"Computer\":";
        WriteRows(out, services.Get(), L"SELECT Manufacturer, Model FROM Win32_ComputerSystem",
            {"Manufacturer", "Model"});
        out << ",\n  \"Firmware\":";
        WriteRows(out, services.Get(), L"SELECT Manufacturer, SMBIOSBIOSVersion FROM Win32_BIOS",
            {"Manufacturer", "SMBIOSBIOSVersion"});
        out << ",\n  \"Drivers\":";
        WriteRows(out, services.Get(),
            L"SELECT DeviceName, DriverVersion, DriverProviderName, InfName FROM Win32_PnPSignedDriver"
            L" WHERE DeviceID LIKE 'ACPI\\\\ERH%' OR DeviceID LIKE 'ACPI\\\\HMRG%' OR DeviceID LIKE 'ACPI\\\\ERK%'"
            L" OR DeviceName LIKE '%Erhai%' OR DeviceName LIKE '%OnePlus Pad%'",
            {"DeviceName", "DriverVersion", "DriverProviderName", "InfName"});
        out << ",\n  \"Display\":";
        if (auto display = ReadDisplay())
        {
            out << "{\"Width\":" << display->current.width << ",\"Height\":" << display->current.height
                << ",\"Hertz\":" << display->current.hertz << ",\"Scale\":";
            if (display->scale) out << display->scale->current;
            else out << "null";
            out << ",\"ScaleOptions\":[";
            if (display->scale)
            {
                bool first = true;
                for (int percent : display->scale->options)
                {
                    if (!first) out << ',';
                    first = false;
                    out << percent;
                }
            }
            out << "],\"Modes\":[";
            bool firstMode = true;
            for (auto mode : display->modes)
            {
                if (!firstMode) out << ',';
                firstMode = false;
                out << "{\"Width\":" << mode.width << ",\"Height\":" << mode.height
                    << ",\"Hertz\":" << mode.hertz << '}';
            }
            out << ']';
            out << ",\"DisplayTest\":";
            auto alternative = std::find_if(display->modes.begin(), display->modes.end(),
                [&](auto mode) { return mode != display->current; });
            if (alternative != display->modes.end())
                out << "{\"Width\":" << alternative->width << ",\"Height\":" << alternative->height
                    << ",\"Hertz\":" << alternative->hertz << ",\"Result\":"
                    << ValidateDisplayMode(display->device, *alternative) << '}';
            else out << "null";
            out << '}';
        }
        else out << "null";
        out << ",\n  \"Brightness\":";
        if (auto brightness = ReadBrightness()) out << *brightness;
        else out << "null";
        out << ",\n  \"Audio\":";
        if (auto audio = ReadAudio())
            out << "{\"Volume\":" << audio->volume << ",\"Muted\":" << (audio->muted ? "true" : "false") << '}';
        else out << "null";
        WriteHardware(out);
        out << "\n}\n";
        out.close();
        return static_cast<bool>(out);
    }
}
