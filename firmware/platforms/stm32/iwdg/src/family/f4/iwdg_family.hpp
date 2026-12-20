#pragma once
// The F4's independent watchdog (RM0383 IWDG).
#include "stm32_device.h"

namespace stm32_iwdg::family {

inline IWDG_TypeDef *instance() noexcept { return IWDG; }

} // namespace stm32_iwdg::family
