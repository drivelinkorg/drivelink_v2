#pragma once

// The tinyusb device settings every STM32 target shares: one full-speed CDC
// interface on the Synopsys dwc2 core without DMA, under FreeRTOS. A
// target's config/tusb_config.h names its MCU (CFG_TUSB_MCU), its buffer
// section and alignment, and includes this.

#define CFG_TUSB_OS OPT_OS_FREERTOS
#define CFG_TUD_ENABLED 1
#define CFG_TUD_MAX_SPEED OPT_MODE_FULL_SPEED
#define CFG_TUD_DWC2_DMA_ENABLE 0
#define CFG_TUD_CDC 1
#define CFG_TUD_CDC_RX_BUFSIZE 2048
#define CFG_TUD_CDC_TX_BUFSIZE 2048
#define CFG_TUD_CDC_TX_OVERWRITABLE_IF_NOT_CONNECTED 0
#define CFG_TUD_TASK_QUEUE_SZ 32
