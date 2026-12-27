#pragma once

// The F411's clock plan, pure and checked at compile time (as the H723's
// H723ClockPlan in stm32_boot/clock_plan.hpp, whose divider and timer-clock
// checks it shares). Every limit is RM0383 Rev 4's (RCC, PWR, embedded
// flash) and DS10314 Rev 8's for the STM32F411xC/E at 2.7-3.6 V; src/clocks.cpp
// applies the plan.

#include <cstdint>

#include "stm32_boot/clock_plan_checks.hpp"

namespace aux_f411 {

/// PWR_CR VOS: the regulator scale, which caps HCLK (RM0383 PWR_CR).
enum class VoltageScale : uint8_t {
    Scale3 = 1, ///< HCLK <= 64 MHz
    Scale2 = 2, ///< HCLK <= 84 MHz (reset value)
    Scale1 = 3, ///< HCLK <= 100 MHz
};

/// The main PLL from the HSE: VCO = HSE / m * n, SYSCLK = VCO / p, the USB
/// OTG FS clock = VCO / q.
struct PllConfig {
    uint8_t m = 25u;  ///< PLLM 2..63, VCO input 1..2 MHz
    uint16_t n = 192u; ///< PLLN 50..432, VCO output 100..432 MHz
    uint8_t p = 2u;   ///< PLLP 2, 4, 6 or 8
    uint8_t q = 4u;   ///< PLLQ 2..15, 48 MHz for USB
};

struct ClockPlan {
    uint32_t hse_hz = 0u;
    VoltageScale vos = VoltageScale::Scale1;
    PllConfig pll{};
    uint16_t hpre = 1u;  ///< AHB divider
    uint8_t ppre1 = 2u;  ///< APB1 divider, APB1 <= 50 MHz
    uint8_t ppre2 = 1u;  ///< APB2 divider, APB2 <= 100 MHz
};

enum class ClockError : uint8_t {
    Ok = 0,
    InvalidHse,
    InvalidPll,
    InvalidVcoInput,
    InvalidVcoOutput,
    InvalidDivider,
    HclkExceeded,
    Apb1Exceeded,
    Apb2Exceeded,
    InvalidUsbClock,
};

struct [[nodiscard]] ClockResult {
    bool valid{};
    ClockError error{ClockError::Ok};
    uint32_t sysclk_hz{};
    uint32_t hclk_hz{};
    uint32_t pclk1_hz{};
    uint32_t pclk2_hz{};
    uint32_t apb1_tim_hz{}; ///< TIM2-TIM5
    uint32_t apb2_tim_hz{}; ///< TIM1, TIM9-TIM11
    uint32_t usb_hz{};
    uint8_t flash_wait_states{};
};

namespace detail {

inline constexpr uint32_t kMaxApb1Hz = 50'000'000u;
inline constexpr uint32_t kMaxApb2Hz = 100'000'000u;

constexpr uint32_t maxHclkHz(VoltageScale vos) {
    switch (vos) {
        case VoltageScale::Scale3: return 64'000'000u;
        case VoltageScale::Scale2: return 84'000'000u;
        case VoltageScale::Scale1: return 100'000'000u;
    }
    return 0u;
}

/// FLASH_ACR LATENCY for HCLK at 2.7-3.6 V (RM0383 Table 5).
constexpr uint8_t flashWaitStates(uint32_t hclk_hz) {
    if (hclk_hz <= 30'000'000u) { return 0u; }
    if (hclk_hz <= 64'000'000u) { return 1u; }
    if (hclk_hz <= 90'000'000u) { return 2u; }
    return 3u;
}

} // namespace detail

constexpr ClockResult validateClockPlan(const ClockPlan& plan) {
    ClockResult out{};
    // The HSE crystal range (DS10314 fOSC_IN, 4-26 MHz).
    if (plan.hse_hz < 4'000'000u || plan.hse_hz > 26'000'000u) {
        out.error = ClockError::InvalidHse;
        return out;
    }
    const auto& pll = plan.pll;
    if (pll.m < 2u || pll.m > 63u || pll.n < 50u || pll.n > 432u ||
        (pll.p != 2u && pll.p != 4u && pll.p != 6u && pll.p != 8u) || pll.q < 2u || pll.q > 15u) {
        out.error = ClockError::InvalidPll;
        return out;
    }
    const uint32_t vco_in = plan.hse_hz / pll.m;
    if (plan.hse_hz % pll.m != 0u || vco_in < 1'000'000u || vco_in > 2'000'000u) {
        out.error = ClockError::InvalidVcoInput;
        return out;
    }
    const uint32_t vco = vco_in * pll.n;
    if (vco < 100'000'000u || vco > 432'000'000u) {
        out.error = ClockError::InvalidVcoOutput;
        return out;
    }
    if (!stm32_boot::detail::isValidCoreOrAhbDivider(plan.hpre) ||
        !stm32_boot::detail::isValidApbDivider(plan.ppre1) ||
        !stm32_boot::detail::isValidApbDivider(plan.ppre2)) {
        out.error = ClockError::InvalidDivider;
        return out;
    }
    out.sysclk_hz = vco / pll.p;
    out.hclk_hz = out.sysclk_hz / plan.hpre;
    out.pclk1_hz = out.hclk_hz / plan.ppre1;
    out.pclk2_hz = out.hclk_hz / plan.ppre2;
    out.apb1_tim_hz = stm32_boot::detail::timerClockFromApb(out.hclk_hz, out.pclk1_hz, plan.ppre1);
    out.apb2_tim_hz = stm32_boot::detail::timerClockFromApb(out.hclk_hz, out.pclk2_hz, plan.ppre2);
    if (out.hclk_hz > detail::maxHclkHz(plan.vos)) {
        out.error = ClockError::HclkExceeded;
        return out;
    }
    if (out.pclk1_hz > detail::kMaxApb1Hz) {
        out.error = ClockError::Apb1Exceeded;
        return out;
    }
    if (out.pclk2_hz > detail::kMaxApb2Hz) {
        out.error = ClockError::Apb2Exceeded;
        return out;
    }
    // The OTG FS needs 48 MHz from PLLQ (RM0383 RCC_PLLCFGR "The USB OTG FS
    // requires a 48 MHz clock to work correctly").
    out.usb_hz = vco / pll.q;
    if (out.usb_hz != 48'000'000u || vco % pll.q != 0u) {
        out.error = ClockError::InvalidUsbClock;
        return out;
    }
    out.flash_wait_states = detail::flashWaitStates(out.hclk_hz);
    out.valid = true;
    return out;
}

/// The Black Pill's plan: 25 MHz crystal / 25 = 1 MHz, x192 = 192 MHz VCO,
/// /2 = 96 MHz SYSCLK and HCLK, /4 = 48 MHz USB; APB1 48 MHz (timers 96),
/// APB2 96 MHz; Scale 1; 3 wait states.
inline constexpr ClockPlan kClockPlan{
    .hse_hz = 25'000'000u,
    .vos = VoltageScale::Scale1,
    .pll = {.m = 25u, .n = 192u, .p = 2u, .q = 4u},
    .hpre = 1u,
    .ppre1 = 2u,
    .ppre2 = 1u,
};

inline constexpr ClockResult kClocks = validateClockPlan(kClockPlan);
static_assert(kClocks.valid, "the F411 clock plan breaks an RM0383 limit");
static_assert(kClocks.hclk_hz == 96'000'000u && kClocks.usb_hz == 48'000'000u);

} // namespace aux_f411
