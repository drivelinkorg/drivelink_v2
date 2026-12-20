#pragma once
// H7 parts of the shared STM32 clock (src/clock.cpp).
#include "stm32_device.h"

namespace stm32_core_os::family {

/// The Cortex-M7's DWT ignores writes until its lock access register is
/// written with the CoreSight key (core_cm7.h DWT_Type::LAR).
inline void unlockCycleCounter() noexcept
{
    DWT->LAR = 0xC5ACCE55u;
    __DSB();
}

/// TIM5's clock: RCC APB1LENR (RM0468), read back so the enable has landed.
inline void enableTim5Clock() noexcept
{
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM5);
    (void)RCC->APB1LENR;
}

} // namespace stm32_core_os::family
