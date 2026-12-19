#pragma once

// H7 part of UsbCdc: OTG_HS (USB1) run in full-speed mode on its embedded
// FS PHY (PA11/PA12). The USB regulator is enabled with USB33DEN and must
// report USB33RDY before the core is clocked (RM0468 "PWR control register
// 3", "USB OTG").

#include <cstdint>

#include "core_os/clock.hpp"
#include "stm32_device.h"

#define DRIVELINK_STM32_USB_IRQ_HANDLER OTG_HS_IRQHandler

namespace stm32_usb::family {

inline constexpr uintptr_t kBase = USB1_OTG_HS_PERIPH_BASE;
inline constexpr IRQn_Type kIrq = OTG_HS_IRQn;

inline void enablePinClock()
{
    LL_AHB4_GRP1_EnableClock(LL_AHB4_GRP1_PERIPH_GPIOA);
    (void)RCC->AHB4ENR;
}

inline bool powerUp()
{
    PWR->CR3 |= PWR_CR3_USB33DEN;
    const auto start = core_os::nowUs();
    while ((PWR->CR3 & PWR_CR3_USB33RDY) == 0) {
        if (core_os::nowUs() - start > 100'000) {
            return false;
        }
    }
    return true;
}

inline void enableClock()
{
    LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_USB1OTGHS);
    (void)RCC->AHB1ENR;
}

inline void pulseReset()
{
    RCC->AHB1RSTR |= RCC_AHB1RSTR_USB1OTGHSRST;
    (void)RCC->AHB1RSTR;
    RCC->AHB1RSTR &= ~RCC_AHB1RSTR_USB1OTGHSRST;
    (void)RCC->AHB1RSTR;
}

} // namespace stm32_usb::family
