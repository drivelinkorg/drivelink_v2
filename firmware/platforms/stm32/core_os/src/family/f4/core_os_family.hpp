#pragma once
// F4 parts of the shared STM32 clock (src/clock.cpp).
#include "stm32_device.h"

namespace stm32_core_os::family {

/// The Cortex-M4's DWT has no lock access register (core_cm4.h DWT_Type), so
/// TRCENA alone opens the cycle counter.
inline void unlockCycleCounter() noexcept {}

/// TIM5's clock: RCC APB1ENR (RM0383). ST's LL reads the register back.
inline void enableTim5Clock() noexcept { LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM5); }

} // namespace stm32_core_os::family
