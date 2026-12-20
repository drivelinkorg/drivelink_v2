#pragma once
// F4 port clocks: one enable bit per port in RCC AHB1ENR (RM0383 RCC_AHB1ENR,
// GPIOAEN at bit 0 .. GPIOHEN at bit 7).
#include "stm32_device.h"

namespace stm32_gpio::family {

inline volatile uint32_t &portClockEnable() noexcept { return RCC->AHB1ENR; }

} // namespace stm32_gpio::family
