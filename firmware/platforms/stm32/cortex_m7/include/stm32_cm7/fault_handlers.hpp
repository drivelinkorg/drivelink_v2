#pragma once

#include <cstdint>

#include "stm32_boot/handoff.hpp"
#include "stm32_cm/fault_trampolines.hpp"

namespace stm32_cm7 {

// Register the SRAM4 handoff block and ECC flush slot used by fault handlers,
// and enable MemManage, BusFault, and UsageFault in SCB->SHCSR.
void configureFaultHandlers(
    volatile stm32_boot::HandoffBlock* handoff,
    volatile uint32_t* ecc_flush_word);

}  // namespace stm32_cm7

// drivelinkStm32FaultHandler() (stm32_cm/fault_trampolines.hpp) records the
// fault in the handoff block and resets.
