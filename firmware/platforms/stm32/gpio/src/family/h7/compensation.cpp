// The H7 I/O compensation cell: SYSCFG_CCCSR (RM0468 Rev 3 §12.4.7).
#include "stm32_gpio/compensation.hpp"

#include "stm32_device.h"
#include "stm32_gpio/irq_mask.hpp"

namespace stm32_gpio {

// RM0468 doesn't say which clock the cell needs. RM0455 (STM32H7A3/7B3, the same cell)
// §11.3.11 names CSI and gives this order without a wait: CSI, the SYSCFG clock, EN.
void enableCompensation() noexcept
{
    const IrqMask mask;
    RCC->CR = RCC->CR | RCC_CR_CSION;
    RCC->APB4ENR = RCC->APB4ENR | RCC_APB4ENR_SYSCFGEN;
    const uint32_t read_back = RCC->APB4ENR; // the clock runs before the next access
    (void)read_back;
    // CS stays 0: the cell's own code. HSLV must stay 0: above 2.5 V it may be destructive.
    SYSCFG->CCCSR = (SYSCFG->CCCSR & ~(SYSCFG_CCCSR_CS | SYSCFG_CCCSR_HSLV)) | SYSCFG_CCCSR_EN;
}

} // namespace stm32_gpio
