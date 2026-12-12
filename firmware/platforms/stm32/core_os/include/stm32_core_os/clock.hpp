#pragma once

#include <cstdint>

namespace stm32_core_os {

struct ClockDiagnostics {
    uint32_t wraps = 0u;
    uint32_t max_isr_latency_us = 0u;
    uint32_t missed_overflows = 0u;
};

// Start TIM6 at 1 MHz. The target supplies its verified kernel clock and optional
// CPU frequency for DWT-based missed-overflow detection.
// Platform invariant: interrupts must not be masked for >= 65.536 ms.
bool startClock(uint32_t timer_hz, uint32_t cpu_hz = 0u);

ClockDiagnostics clockDiagnostics();

} // namespace stm32_core_os
