#pragma once

#define CFG_TUSB_MCU OPT_MCU_STM32H7
#define CFG_TUD_MEM_SECTION __attribute__((section(".dma_bss")))
#define CFG_TUD_MEM_ALIGN __attribute__((aligned(32)))

#include "drivelink_tusb_config.h"
