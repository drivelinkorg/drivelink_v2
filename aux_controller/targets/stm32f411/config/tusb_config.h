#pragma once

// OTG_FS with no VBUS pin wired: VBUS sensing off, so tinyusb sets
// GCCFG.NOVBUSSENS and forces B-valid (usb/src/family/f4/usb_family.hpp).
#define CFG_TUSB_MCU OPT_MCU_STM32F4
#define CFG_TUD_VBUS_DETECT_HW 0
#define CFG_TUD_MEM_SECTION
#define CFG_TUD_MEM_ALIGN __attribute__((aligned(4)))

#include "drivelink_tusb_config.h"
