#pragma once

#include <array>

#include "stm32_octospi/indirect.hpp"
#include "target_config.hpp"

namespace target_stm32h723 {

// WeAct OCTOSPIM port 1 pin assignments in CLK, NCS, IO0..IO3 order.
// Alternate functions are from the STM32H72 GPIO modes table.
inline constexpr std::array<stm32_octospi::Pin, 6> kNorPins{{
    {1, 2, 9}, {1, 6, 10}, {3, 11, 9}, {3, 12, 9}, {4, 2, 9}, {3, 13, 9},
}};

// OCTOSPISEL=0 uses HCLK3. Round the divisor up to keep SCK at or below
// 30 MHz even if a later target clock plan uses a different HCLK3.
inline constexpr uint32_t kNorMaxSckHz = 30'000'000;
inline constexpr uint32_t kNorClockDivisor = 1 + (kClockSummary.axi_hz - 1) / kNorMaxSckHz;
static_assert(kNorClockDivisor <= 256);
inline constexpr uint8_t kNorPrescaler = kNorClockDivisor - 1;

// The loader runs on the reset clock: HSI 64 MHz with HCLK3 undivided.
inline constexpr uint32_t kLoaderHclkHz = 64'000'000;
inline constexpr uint32_t kLoaderNorClockDivisor = 1 + (kLoaderHclkHz - 1) / kNorMaxSckHz;
inline constexpr uint8_t kLoaderNorPrescaler = kLoaderNorClockDivisor - 1;
static_assert(kLoaderNorPrescaler == 2);  // 21.3 MHz SCK.

}  // namespace target_stm32h723
