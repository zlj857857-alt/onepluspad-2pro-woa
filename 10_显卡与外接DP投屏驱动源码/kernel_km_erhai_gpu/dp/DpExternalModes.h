// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro, 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// SPDX-License-Identifier: BSD-2-Clause-Patent
// The timings a display is offered with. No allocation or I/O.
#pragma once
#include <Sm8750DpuOutput.h>
#include "DpLinkTrain.h"

namespace sm8750dp {

enum class DpPixelFormat : uint8_t { Rgb8, Rgb10, Ycbcr420 };

struct DpExternalAxis {
  uint16_t total, active, syncWidth, backPorch, frontPorch;
  bool positiveSync;
  constexpr bool operator==(const DpExternalAxis &) const = default;
};

struct DpExternalTiming {
  DpExternalAxis horizontal, vertical;
  uint32_t pixelHz, refresh16_16;
  constexpr bool operator==(const DpExternalTiming &) const = default;
};

struct DpExternalModes {
  static constexpr size_t kMaxModes = 16;
  static constexpr uint32_t kFirstTimingId = 1000;
  size_t count = 0;
  DpExternalTiming modes[kMaxModes]{};

  constexpr uint32_t timingId(size_t index) const { return index < count ? kFirstTimingId + uint32_t(index) : 0; }
};

constexpr uint32_t kDpMaxPixelKhz = 675000;   // dp_display.c DP_MAX_PIXEL_CLK_KHZ, one pixel a clock

constexpr Sm8750DpuTiming dpuTiming(const DpExternalTiming &t)
{
  const DpExternalAxis &h = t.horizontal, &v = t.vertical;
  return {h.active, h.frontPorch, h.syncWidth, h.backPorch, v.active, v.frontPorch, v.syncWidth, v.backPorch,
          t.pixelHz / 1000, !h.positiveSync, !v.positiveSync};
}

// Keep detailed timings (including the base preferred timing) before VICs, in EDID
// order within each group. WDDM publishes active/total sizes and clock, not
// the porches or polarity. Use the first full timing for each such signal.
inline DpExternalModes buildDpExternalModes(const EdidInfo &edid, DpLink link, DpPixelFormat format)
{
  DpExternalModes table;
  if (format != DpPixelFormat::Rgb8 || !validDpLink(link) || link.rateKhz > kSm8750DpMaxRateKhz ||
      edid.modeCount > EdidInfo::kMaxModes || edid.vicCount > EdidInfo::kMaxVics || edid.tile.multiTile()) return table;

  uint8_t priority[DpExternalModes::kMaxModes]{};
  for (size_t i = 0; i < edid.candidateCount(); ++i) {
    const EdidMode mode = edid.candidate(i);
    const DpTiming &t = mode.timing;
    if (!mode.rgb || !dpStreamFits(t, link) || t.pixelKhz > kDpMaxPixelKhz) continue;
    if (t.hActive < 640 || t.hActive > 3840 || t.vActive < 400 || t.vActive > 2400) continue;
    const uint16_t hTotal = uint16_t(t.hActive + t.hBlank), vTotal = uint16_t(t.vActive + t.vBlank);
    const uint32_t pixelHz = t.pixelKhz * 1000;
    const uint32_t framePixels = uint32_t(hTotal) * vTotal;
    const uint64_t periodQ12 = (uint64_t(framePixels) * 40960000 + t.pixelKhz / 2) / t.pixelKhz;
    if (periodQ12 < 4096 || periodQ12 > UINT32_MAX) continue;
    const uint64_t refresh = ((uint64_t(pixelHz) << 16) + framePixels / 2) / framePixels;
    if (refresh > UINT32_MAX) continue;  // not representable in 16.16
    const DpExternalTiming timing{
      {hTotal, t.hActive, t.hSyncWidth, uint16_t(t.hBlank - t.hSyncOffset - t.hSyncWidth), t.hSyncOffset, t.hSyncPositive},
      {vTotal, t.vActive, t.vSyncWidth, uint16_t(t.vBlank - t.vSyncOffset - t.vSyncWidth), t.vSyncOffset, t.vSyncPositive},
      pixelHz, uint32_t(refresh),
    };
    if (!sm8750DpuMixers(dpuTiming(timing))) continue;
    size_t index = 0;
    for (; index < table.count; ++index) {
      const auto &old = table.modes[index];
      if (old.pixelHz == pixelHz && old.horizontal.total == hTotal && old.vertical.total == vTotal &&
          old.horizontal.active == t.hActive && old.vertical.active == t.vActive) break;
    }
    if (index != table.count) continue;
    // Never evict the first usable mode or a detailed timing. On a long TV
    // list reserve room for native, 50/60 and high rates ahead of film VICs.
    const uint8_t rank = !mode.vic ? 4 : edid.nativeVic(mode.vic) ? 3 :
                         refresh == 60u * 65536 ? 2 : refresh >= 50u * 65536 ? 1 : 0;
    if (table.count == DpExternalModes::kMaxModes) {
      size_t drop = table.count;
      uint8_t worst = rank;
      for (size_t j = table.count - 1; j > 0; --j) {
        if (priority[j] < worst) { worst = priority[j]; drop = j; }
      }
      if (drop == table.count) continue;
      for (size_t j = drop + 1; j < table.count; ++j) {
        table.modes[j-1] = table.modes[j];
        priority[j-1] = priority[j];
      }
      --table.count;
    }
    priority[table.count] = rank;
    table.modes[table.count++] = timing;
  }
  return table;
}

} // namespace sm8750dp
