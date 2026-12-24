#pragma once
// The F4 register layout for the shared STM32 sources: ST's stm32f411xe.h
// (STM32F411xE) over the host core_cm4.h next to this file, with RCC and the
// GPIO ports moved into host memory. Timers come from each test's own unit
// table, so their bases are never dereferenced.
#include <cstdint>

// doctest.h pulls in <windows.h>/<wingdi.h> on Windows, which defines ERROR as 0
// and breaks ST's `enum { SUCCESS = 0, ERROR = !SUCCESS } ErrorStatus` in stm32f4xx.h.
#ifdef ERROR
#undef ERROR
#endif
#include "stm32f4xx.h"

namespace f4_shim {
inline constexpr unsigned kPorts = 8; // A..H
extern GPIO_TypeDef gpio[kPorts];
extern RCC_TypeDef rcc;
extern SYSCFG_TypeDef syscfg;
} // namespace f4_shim

#undef RCC
#undef SYSCFG
#undef GPIOA_BASE
#undef GPIOB_BASE
#define RCC (&f4_shim::rcc)
#define SYSCFG (&f4_shim::syscfg)
#define GPIOA_BASE (reinterpret_cast<uintptr_t>(&f4_shim::gpio[0]))
#define GPIOB_BASE (reinterpret_cast<uintptr_t>(&f4_shim::gpio[1]))
