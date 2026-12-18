#pragma once
// The F411's device headers for the shared STM32 platform: the sources every
// STM32 target builds include this, never a family header, so each target
// names its own CMSIS device header and the LL headers the platform uses.
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_iwdg.h"
