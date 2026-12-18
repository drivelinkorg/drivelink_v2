#pragma once

// F4 part of UsbCdc: OTG_FS on PA11/PA12 with its own PHY, which needs
// the 48 MHz clock from the main PLL's Q output (RM0383 "USB on-the-go
// full-speed"). VBUS sensing is off: tinyusb sets GCCFG.NOVBUSSENS and
// forces B-valid when CFG_TUD_VBUS_DETECT_HW is 0, so PA9 stays free.

#include <cstdint>

#include "stm32_device.h"
#include "tusb.h"

#define DRIVELINK_STM32_USB_IRQ_HANDLER OTG_FS_IRQHandler

static_assert(CFG_TUD_VBUS_DETECT_HW == 0, "the F4 USB runs with VBUS sensing off");

namespace stm32_usb::family {

inline constexpr uintptr_t kBase = USB_OTG_FS_PERIPH_BASE;
inline constexpr IRQn_Type kIrq = OTG_FS_IRQn;

inline void enablePinClock()
{
    LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOA);
    (void)RCC->AHB1ENR;
}

// The OTG_FS PHY is powered with VDD; there is no USB regulator to start.
inline bool powerUp()
{
    return true;
}

inline void enableClock()
{
    LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_OTGFS);
    (void)RCC->AHB2ENR;
}

inline void pulseReset()
{
    RCC->AHB2RSTR |= RCC_AHB2RSTR_OTGFSRST;
    (void)RCC->AHB2RSTR;
    RCC->AHB2RSTR &= ~RCC_AHB2RSTR_OTGFSRST;
    (void)RCC->AHB2RSTR;
}

} // namespace stm32_usb::family
