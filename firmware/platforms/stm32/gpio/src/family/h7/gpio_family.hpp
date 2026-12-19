#pragma once
// H7 port clocks: one enable bit per port in RCC AHB4ENR (RM0468 RCC_AHB4ENR).
#include "stm32_device.h"

namespace stm32_gpio::family {

inline volatile uint32_t &portClockEnable() noexcept { return RCC->AHB4ENR; }

} // namespace stm32_gpio::family
