#pragma once

#include "stm32_nor/w25q64.hpp"

namespace stm32_core_os {

/// Scratch access for the bench image after kvInit() has probed the device.
stm32_nor::NorFlash& benchScratch();
int benchRemountKv();

}  // namespace stm32_core_os
