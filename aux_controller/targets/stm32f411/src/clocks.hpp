#pragma once

#include <cstdint>

namespace aux_f411 {

struct ClockRates {
    uint32_t sysclk_hz = 0u;
    uint32_t hclk_hz = 0u;
    uint32_t pclk1_hz = 0u;
    uint32_t pclk2_hz = 0u;
};

/// Apply kClockPlan (include/aux_f411/clock_plan.hpp): HSE, the main PLL,
/// VOS, flash wait states and the bus dividers, then check RCC's rates
/// against the plan. Starts from reset or from ROM DFU's Go (PLL on from the
/// HSE at 60 MHz, AN2606). False if an oscillator, the PLL or VOS never
/// became ready (bounded waits) or the rates differ; the core then runs on
/// the HSI.
bool initClocks() noexcept;

/// The rates RCC reports now (ST LL).
ClockRates queryClockRates() noexcept;

} // namespace aux_f411
