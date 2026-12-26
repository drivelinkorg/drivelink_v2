#pragma once

#include <cstdint>

namespace stm32_cm {

/// Every NVIC enable and pending bit cleared. Core exceptions and SysTick stay
/// as they are.
void clearNvic();

/// Interrupts off, SysTick stopped, every NVIC enable and pending bit
/// cleared, the configurable faults disabled and their status cleared: the
/// core as a loader leaves it before it starts another image.
void quietCore();

/// Point VTOR at `vector_base`, clear CONTROL and BASEPRI, load MSP from the
/// table, enable interrupts and branch to its reset handler. Call it after
/// quietCore() (and, on a Cortex-M7, with its caches and MPU off).
[[noreturn]] void branchToVectorTable(uint32_t vector_base);

}  // namespace stm32_cm
