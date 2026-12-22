#pragma once

#include <cstdint>

namespace stm32_cm {

/// Call once from the code that defines drivelinkStm32FaultHandler: it links
/// this library's fault vectors (HardFault, MemManage, BusFault,
/// UsageFault, NMI and Default_Handler), which override the startup file's
/// weak ones.
void linkFaultTrampolines();

}  // namespace stm32_cm

/// Each trampoline branches here with the stacked frame (MSP or PSP, as the
/// exception's EXC_RETURN says), its reason (1 HardFault, 2 MemManage,
/// 3 BusFault, 4 UsageFault, 8 NMI or an unexpected exception) and EXC_RETURN.
/// The image that links the trampolines defines it.
extern "C" [[noreturn]] void drivelinkStm32FaultHandler(
    const uint32_t* stacked_frame,
    uint32_t reason_raw,
    uint32_t exc_return);
