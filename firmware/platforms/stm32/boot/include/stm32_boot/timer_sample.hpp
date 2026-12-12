#pragma once

#include <cstdint>

namespace stm32_boot {

// If an update is pending, count is sampled after the unhandled wrap.
constexpr int64_t extendedTimerUs(uint32_t wraps, uint16_t count, bool update_pending)
{
    return ((static_cast<int64_t>(wraps) + (update_pending ? 1 : 0)) << 16) + count;
}

constexpr uint64_t extendedTimerUs32(uint32_t wraps, uint32_t count, bool update_pending)
{
    return ((static_cast<uint64_t>(wraps) + (update_pending ? 1u : 0u)) << 32) + count;
}

// Returns true if the DWT cycle delta between consecutive overflow interrupts
// exceeds 1.5x the 65.536 ms rollover interval, indicating a missed wrap.
constexpr bool overflowDeltaMissedWrap(uint32_t dwt_delta_cycles, uint32_t expected_wrap_cycles)
{
    return expected_wrap_cycles != 0u &&
           dwt_delta_cycles > (expected_wrap_cycles + (expected_wrap_cycles / 2u));
}

} // namespace stm32_boot
