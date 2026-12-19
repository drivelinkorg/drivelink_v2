#pragma once
// The H7's independent watchdog for core 1 (RM0468 IWDG1).
#include "stm32_device.h"

namespace stm32_iwdg::family {

inline IWDG_TypeDef *instance() noexcept { return IWDG1; }

} // namespace stm32_iwdg::family
