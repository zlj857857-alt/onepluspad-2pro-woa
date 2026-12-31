#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
// Cumulative CPU times from GetSystemTimes (100 ns units), plus the sample time
// from GetTickCount64. GPU/CPU temperature and disk/GPU stats are out of scope.
struct CpuTimesRaw
{
    std::uint64_t idle = 0;
    std::uint64_t kernel = 0;  // Includes idle time.
    std::uint64_t user = 0;
    std::uint64_t timestampMs = 0;
};

struct CpuUsageRaw
{
    double usagePercent = 0.0;
    double userPercent = 0.0;
    double kernelPercent = 0.0;
};

// Computes a delta over two samples. Returns empty for the first sample,
// non-positive/out-of-order counters, or a gap outside (0, 8000] ms.
[[nodiscard]] std::optional<CpuUsageRaw> ComputeCpuUsage(const CpuTimesRaw& previous,
                                                         const CpuTimesRaw& current) noexcept;

// Bytes/second from cumulative counters. Returns empty when the interval is
// outside (0, 8000] ms or counters went backwards.
[[nodiscard]] std::optional<double> ComputeByteRate(std::uint64_t previous, std::uint64_t current,
                                                    std::uint64_t elapsedMilliseconds) noexcept;

// Per-instance stateful sampler. Not shared between ErhaiHardware instances.
class SystemMetricsSampler final
{
public:
    [[nodiscard]] Result<SystemMetrics> Sample();

private:
    struct NetworkBaseline
    {
        std::wstring interfaceId;
        std::uint64_t receivedBytes = 0;
        std::uint64_t sentBytes = 0;
        std::uint64_t timestampMs = 0;
    };

    std::mutex mutex_;
    bool haveCpu_ = false;
    CpuTimesRaw lastCpu_{};
    std::optional<NetworkBaseline> lastNetwork_;
};
}  // namespace Erhai::Hardware::Detail
