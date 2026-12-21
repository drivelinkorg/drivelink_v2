#pragma once

#include <cstdint>

#include "drivelink/hwcaps/registry.hpp"
#include "platform_limits.hpp"
#include "stm32_boot/clock_plan.hpp"

namespace target_stm32h723 {

struct BoardTargetConfig {
    drivelink::hwcaps::BoardId board_id;
    uint32_t hse_hz;
};

// Crystal frequency is board data (multi_controller/D-7), never hard-coded inside clocks.cpp.
constexpr BoardTargetConfig boardConfigFor(drivelink::hwcaps::BoardId id) {
    switch (id) {
        case drivelink::hwcaps::BoardId::WeactMiniStm32h723:
        default:
            return {drivelink::hwcaps::BoardId::WeactMiniStm32h723, 25'000'000u};
    }
}

inline constexpr auto kSelectedBoard = boardConfigFor(drivelink::hwcaps::BoardId::WeactMiniStm32h723);

// The board reserves TIM5 for the 1 MHz timebase and alarm.
inline constexpr const char* kMonotonicTimerName = "TIM5";

// AN2606 Pattern 10 STM32H72xxx/73xxx system-memory ROM bootloader entry address
// (verified against AN2606 and WeAct MiniSTM32H723 hardware).
inline constexpr uint32_t kRomDfuBase = 0x1FF09800u;

// 480 MHz SYSCLK in VOS0 (no CPU_FREQ_BOOST): 480 MHz allows exact 48 MHz USB
// from PLL1Q (/10), whereas 520 MHz cannot integer-divide to 48 MHz.
inline constexpr stm32_boot::H723ClockPlan kClockPlan = {
    .hse_hz = kSelectedBoard.hse_hz,
    .supply = stm32_boot::SupplyConfig::Ldo,
    .vos = stm32_boot::VoltageScale::Vos0,
    .cpu_freq_boost = false,
    .pll1 = {
        .enabled = true,
        .m = 5u,
        .n = 96u,
        .p = 1u,
        .q = 10u,
        .r = 2u,
        .p_en = true,
        .q_en = true,
        .r_en = false,
        .input_range = stm32_boot::PllInputRange::Range4To8MHz,
        .vco_range = stm32_boot::PllVcoRange::Wide192To836MHz,
    },
    // multi_controller/D-163: PLL2 runs the SPI kernel clocks at 80 MHz (5 MHz ref x 160 =
    // 800 MHz VCO, P = Q = /10), so SPI1-5 reach 10 MHz at /8 and 40 MHz at /2.
    .pll2 = {
        .enabled = true,
        .m = 5u,
        .n = 160u,
        .p = 10u,
        .q = 10u,
        .r = 2u,
        .p_en = true,
        .q_en = true,
        .r_en = false,
        .input_range = stm32_boot::PllInputRange::Range4To8MHz,
        .vco_range = stm32_boot::PllVcoRange::Wide192To836MHz,
    },
    .pll3 = {},
    .dividers = {
        .d1cpre = 1u,
        .hpre = 2u,
        .d1ppre = 2u,
        .d2ppre1 = 2u,
        .d2ppre2 = 2u,
        .d3ppre = 2u,
    },
    .usb_source = stm32_boot::UsbClockSource::Pll1Q,
    // SPI1-3 on PLL2P and SPI4/5 on PLL2Q; I2C keeps PCLK1/PCLK4 (120 MHz).
    .kernel = {
        .spi123 = stm32_boot::Spi123ClockSource::Pll2P,
        .spi45 = stm32_boot::Spi45ClockSource::Pll2Q,
        .i2c1235 = stm32_boot::I2c1235ClockSource::Pclk1,
        .i2c4 = stm32_boot::I2c4ClockSource::Pclk4,
    },
};

inline constexpr auto kClockSummary = stm32_boot::validateH723ClockPlan(kClockPlan);
static_assert(kClockSummary.valid, "Invalid STM32H723 clock plan");
static_assert(kClockSummary.cpu_hz == kReferenceCpuHz);
static_assert(kClockSummary.axi_hz == 240'000'000u);
static_assert(kClockSummary.apb1_hz == 120'000'000u);
static_assert(kClockSummary.apb1_tim_hz == 240'000'000u);
static_assert(kClockSummary.apb2_tim_hz == 240'000'000u);
static_assert(kClockSummary.usb_hz == 48'000'000u);
static_assert(kClockSummary.flash.wait_states == 3u);
static_assert(kClockSummary.flash.wrhighfreq == 3u);
static_assert(kClockSummary.spi123_hz == 80'000'000u);
static_assert(kClockSummary.spi45_hz == 80'000'000u);
static_assert(kClockSummary.i2c1235_hz == 120'000'000u);
static_assert(kClockSummary.i2c4_hz == 120'000'000u);

}  // namespace target_stm32h723
