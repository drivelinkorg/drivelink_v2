// The F4 I/O compensation cell: SYSCFG_CMPCR (RM0383 §7.1 and §7.2.7).
#include "stm32_gpio/compensation.hpp"

#include "stm32_device.h"
#include "stm32_gpio/irq_mask.hpp"

namespace stm32_gpio {

void enableCompensation() noexcept
{
    const IrqMask mask;
    RCC->APB2ENR = RCC->APB2ENR | RCC_APB2ENR_SYSCFGEN;
    const uint32_t read_back = RCC->APB2ENR; // the clock runs before the next access
    (void)read_back;
    // CMP_PD is the enable, despite its name: 0 is power-down.
    SYSCFG->CMPCR = SYSCFG->CMPCR | SYSCFG_CMPCR_CMP_PD;
}

} // namespace stm32_gpio
