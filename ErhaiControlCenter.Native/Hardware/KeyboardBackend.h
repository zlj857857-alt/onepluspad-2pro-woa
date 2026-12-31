#pragma once

#include <span>

#include "ErhaiHardware.h"

namespace Erhai::Hardware::Detail
{
struct PogoSummaryParse
{
    KeyboardState state{};
    HardwareError error{};
};

// Pure decoder for PogoSummaryV1. The first uint32 is the version (must be 1),
// the second is the state: 3=connected, 1/2/4=disconnected, other=unknown.
// Values shorter than 8 bytes or with a non-1 version are InvalidData.
[[nodiscard]] PogoSummaryParse ParsePogoSummary(std::span<const std::byte> value);

// Reads HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\ERKB8750\0\Device Parameters,
// value PogoSummaryV1. A missing key or value is a successful "unknown" read;
// access errors and malformed values are reported as errors.
[[nodiscard]] Result<KeyboardState> ReadKeyboard();
}  // namespace Erhai::Hardware::Detail
