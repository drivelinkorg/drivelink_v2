#pragma once

#include <cstdint>

// Checks the STM32 clock plans share (the H723's H723ClockPlan in
// clock_plan.hpp and the F411's plan in its target). Pure constexpr; each
// family's plan keeps its own PLL ranges, bus limits and flash table.
namespace stm32_boot::detail {

/// An AHB (HPRE) or H7 core (D1CPRE) divider: 1, 2, 4, 8, 16, 64, 128, 256
/// or 512 (there is no /32).
constexpr bool isValidCoreOrAhbDivider(uint16_t div) {
    return div == 1u || div == 2u || div == 4u || div == 8u || div == 16u ||
           div == 64u || div == 128u || div == 256u || div == 512u;
}

/// An APB divider: 1, 2, 4, 8 or 16.
constexpr bool isValidApbDivider(uint8_t div) {
    return div == 1u || div == 2u || div == 4u || div == 8u || div == 16u;
}

/// The timer clock of an APB bus: the bus clock when its divider is 1,
/// otherwise twice the bus clock, never above the AHB clock (TIMPRE = 0, the
/// reset value, on both families).
constexpr uint32_t timerClockFromApb(uint32_t ahb_hz, uint32_t apb_hz, uint8_t apb_div) {
    return (apb_div == 1u) ? apb_hz : ((apb_hz * 2u <= ahb_hz) ? (apb_hz * 2u) : ahb_hz);
}

}  // namespace stm32_boot::detail
