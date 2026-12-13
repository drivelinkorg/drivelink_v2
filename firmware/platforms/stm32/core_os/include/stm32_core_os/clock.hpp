#pragma once

#include <cstdint>

namespace stm32_core_os {

struct ClockDiagnostics {
    uint32_t wraps = 0u;
    uint32_t max_isr_latency_us = 0u;
    uint32_t max_alarm_latency_us = 0u;
};

// Start TIM5 at 1 MHz. Service the update interrupt at least once per turn.
bool startClock(uint32_t timer_hz);

ClockDiagnostics clockDiagnostics();

} // namespace stm32_core_os
