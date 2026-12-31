#include "SystemMetrics.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <psapi.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "HardwareErrors.h"

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "psapi.lib")

namespace Erhai::Hardware::Detail
{
namespace
{
constexpr std::uint64_t kMaximumSampleIntervalMs = 8000;

[[nodiscard]] std::uint64_t FileTimeToUint64(const FILETIME& value) noexcept
{
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}

[[nodiscard]] bool ReadCpuTimes(std::uint64_t& idle, std::uint64_t& kernel, std::uint64_t& user) noexcept
{
    FILETIME idleTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (GetSystemTimes(&idleTime, &kernelTime, &userTime) == FALSE)
        return false;
    idle = FileTimeToUint64(idleTime);
    kernel = FileTimeToUint64(kernelTime);
    user = FileTimeToUint64(userTime);
    return true;
}

[[nodiscard]] HardwareError MemoryFailure() noexcept
{
    const DWORD error = GetLastError();
    return MakeError(HardwareErrorCode::IoFailure, error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
}

void ReadMemory(MemoryMetrics& metrics, bool& valid) noexcept
{
    valid = false;
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) == FALSE)
        return;
    if (status.ullTotalPhys == 0)
        return;

    metrics.totalBytes = status.ullTotalPhys;
    metrics.availableBytes = status.ullAvailPhys;
    metrics.usedBytes = metrics.totalBytes - std::min(metrics.totalBytes, metrics.availableBytes);
    metrics.usagePercent =
        static_cast<double>(metrics.usedBytes) * 100.0 / static_cast<double>(metrics.totalBytes);

    PERFORMANCE_INFORMATION performance{};
    performance.cb = sizeof(performance);
    if (GetPerformanceInfo(&performance, sizeof(performance)) != FALSE)
    {
        const std::uint64_t pageSize = static_cast<std::uint64_t>(performance.PageSize);
        metrics.committedBytes = static_cast<std::uint64_t>(performance.CommitTotal) * pageSize;
        metrics.commitLimitBytes = static_cast<std::uint64_t>(performance.CommitLimit) * pageSize;
    }
    valid = true;
}

[[nodiscard]] std::uint32_t LogicalProcessorCount() noexcept
{
    const DWORD count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (count != 0)
        return count;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors;
}

[[nodiscard]] bool HasUsableGateway(const IP_ADAPTER_ADDRESSES* adapter) noexcept
{
    for (const IP_ADAPTER_GATEWAY_ADDRESS_LH* gateway = adapter->FirstGatewayAddress; gateway != nullptr;
         gateway = gateway->Next)
    {
        if (gateway->Address.lpSockaddr == nullptr)
            continue;
        const ADDRESS_FAMILY family = gateway->Address.lpSockaddr->sa_family;
        if (family == AF_INET)
        {
            const auto* address = reinterpret_cast<const sockaddr_in*>(gateway->Address.lpSockaddr);
            if (address->sin_addr.s_addr != 0)
                return true;
        }
        else if (family == AF_INET6)
        {
            const auto* address = reinterpret_cast<const sockaddr_in6*>(gateway->Address.lpSockaddr);
            if (!IN6_IS_ADDR_UNSPECIFIED(&address->sin6_addr))
                return true;
        }
    }
    return false;
}

[[nodiscard]] std::optional<std::wstring> FindIpv4Address(const IP_ADAPTER_ADDRESSES* adapter)
{
    for (const IP_ADAPTER_UNICAST_ADDRESS_LH* unicast = adapter->FirstUnicastAddress; unicast != nullptr;
         unicast = unicast->Next)
    {
        if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET)
            continue;
        const auto* address = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
        const auto* bytes = reinterpret_cast<const unsigned char*>(&address->sin_addr.s_addr);
        if (bytes[0] == 127)
            continue;  // Loopback.
        return std::to_wstring(bytes[0]) + L"." + std::to_wstring(bytes[1]) + L"." +
               std::to_wstring(bytes[2]) + L"." + std::to_wstring(bytes[3]);
    }
    return std::nullopt;
}

// Selects the adapter the same way as the C# baseline: up, non-loopback,
// non-tunnel, with a non-unspecified gateway. Use the lowest IPv4 interface
// index. Returns a pointer into 'storage'.
[[nodiscard]] const IP_ADAPTER_ADDRESSES* SelectAdapter(const std::vector<std::uint64_t>& storage,
                                                        std::optional<std::wstring>& ipv4) noexcept
{
    if (storage.empty())
        return nullptr;
    const auto* table = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(storage.data());
    const IP_ADAPTER_ADDRESSES* best = nullptr;
    ULONG bestIndex = std::numeric_limits<ULONG>::max();

    for (const IP_ADAPTER_ADDRESSES* adapter = table; adapter != nullptr; adapter = adapter->Next)
    {
        if (adapter->OperStatus != IfOperStatusUp)
            continue;
        if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK || adapter->IfType == IF_TYPE_TUNNEL)
            continue;
        if (!HasUsableGateway(adapter))
            continue;

        const ULONG index = adapter->IfIndex ? adapter->IfIndex : std::numeric_limits<ULONG>::max();
        if (!best || index < bestIndex)
        {
            best = adapter;
            bestIndex = index;
        }
    }
    ipv4 = best ? FindIpv4Address(best) : std::nullopt;
    return best;
}
}  // namespace

std::optional<CpuUsageRaw> ComputeCpuUsage(const CpuTimesRaw& previous, const CpuTimesRaw& current) noexcept
{
    if (current.timestampMs <= previous.timestampMs)
        return std::nullopt;
    const std::uint64_t elapsed = current.timestampMs - previous.timestampMs;
    if (elapsed > kMaximumSampleIntervalMs)
        return std::nullopt;
    if (current.idle < previous.idle || current.kernel < previous.kernel || current.user < previous.user)
        return std::nullopt;

    const std::uint64_t idleDelta = current.idle - previous.idle;
    const std::uint64_t kernelDelta = current.kernel - previous.kernel;
    const std::uint64_t userDelta = current.user - previous.user;
    const std::uint64_t total = kernelDelta + userDelta;
    if (total == 0)
        return std::nullopt;

    const std::uint64_t busyKernel = kernelDelta > idleDelta ? kernelDelta - idleDelta : 0;
    CpuUsageRaw usage;
    usage.userPercent = std::clamp(static_cast<double>(userDelta) * 100.0 / static_cast<double>(total), 0.0, 100.0);
    usage.kernelPercent =
        std::clamp(static_cast<double>(busyKernel) * 100.0 / static_cast<double>(total), 0.0, 100.0);
    usage.usagePercent = std::min(100.0, usage.userPercent + usage.kernelPercent);
    return usage;
}

std::optional<double> ComputeByteRate(std::uint64_t previous, std::uint64_t current,
                                      std::uint64_t elapsedMilliseconds) noexcept
{
    if (elapsedMilliseconds == 0 || elapsedMilliseconds > kMaximumSampleIntervalMs || current < previous)
        return std::nullopt;
    return static_cast<double>(current - previous) * 1000.0 / static_cast<double>(elapsedMilliseconds);
}

Result<SystemMetrics> SystemMetricsSampler::Sample()
{
    std::lock_guard<std::mutex> guard(mutex_);

    SystemMetrics metrics;
    MemoryMetrics memory;
    bool memoryValid = false;
    ReadMemory(memory, memoryValid);
    if (!memoryValid)
        return Result<SystemMetrics>::failure(MemoryFailure());
    metrics.memory = memory;

    const std::uint64_t now = GetTickCount64();

    // CPU: store every readable sample, but report usage only from a delta.
    CpuTimesRaw cpu{};
    cpu.timestampMs = now;
    if (ReadCpuTimes(cpu.idle, cpu.kernel, cpu.user))
    {
        if (haveCpu_)
        {
            if (const auto usage = ComputeCpuUsage(lastCpu_, cpu))
            {
                CpuMetrics cpuMetrics;
                cpuMetrics.usagePercent = usage->usagePercent;
                cpuMetrics.userPercent = usage->userPercent;
                cpuMetrics.kernelPercent = usage->kernelPercent;
                cpuMetrics.logicalProcessors = LogicalProcessorCount();
                metrics.cpu = cpuMetrics;
            }
        }
        lastCpu_ = cpu;
        haveCpu_ = true;
    }
    else
    {
        haveCpu_ = false;
    }

    // Network: select the adapter on every sample so Wi-Fi/Ethernet switches
    // reset the baseline instead of mixing counters from two interfaces.
    ULONG bufferSize = 32 * 1024;
    std::vector<std::uint64_t> adapterStorage;
    bool gotAdapters = false;
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        adapterStorage.assign((static_cast<std::size_t>(bufferSize) + sizeof(std::uint64_t) - 1) /
                                  sizeof(std::uint64_t),
                              0);
        const ULONG result = GetAdaptersAddresses(
            AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                           GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(adapterStorage.data()), &bufferSize);
        if (result == NO_ERROR)
        {
            gotAdapters = true;
            break;
        }
        if (result != ERROR_BUFFER_OVERFLOW)
            break;
    }

    if (gotAdapters)
    {
        std::optional<std::wstring> ipv4;
        const IP_ADAPTER_ADDRESSES* adapter = SelectAdapter(adapterStorage, ipv4);
        if (adapter != nullptr)
        {
            MIB_IF_ROW2 row{};
            row.InterfaceLuid = adapter->Luid;
            if (GetIfEntry2(&row) == NO_ERROR)
            {
                NetworkMetrics network;
                network.name = adapter->FriendlyName != nullptr ? adapter->FriendlyName : L"";
                network.wireless = adapter->IfType == IF_TYPE_IEEE80211;
                network.interfaceId = std::to_wstring(adapter->Luid.Value);
                network.ipv4Address = std::move(ipv4);
                network.receivedBytes = row.InOctets;
                network.sentBytes = row.OutOctets;

                if (lastNetwork_.has_value() && lastNetwork_->interfaceId == network.interfaceId)
                {
                    const std::uint64_t elapsed = now >= lastNetwork_->timestampMs
                                                      ? now - lastNetwork_->timestampMs
                                                      : 0;
                    const auto download = ComputeByteRate(lastNetwork_->receivedBytes, network.receivedBytes, elapsed);
                    const auto upload = ComputeByteRate(lastNetwork_->sentBytes, network.sentBytes, elapsed);
                    if (download.has_value() && upload.has_value())
                    {
                        network.downloadBytesPerSecond = *download;
                        network.uploadBytesPerSecond = *upload;
                    }
                }
                lastNetwork_ = NetworkBaseline{network.interfaceId, network.receivedBytes, network.sentBytes, now};
                metrics.network = std::move(network);
            }
            else
            {
                lastNetwork_.reset();
            }
        }
        else
        {
            lastNetwork_.reset();
        }
    }
    else
    {
        lastNetwork_.reset();
    }

    return Result<SystemMetrics>::success(std::move(metrics));
}
}  // namespace Erhai::Hardware::Detail
