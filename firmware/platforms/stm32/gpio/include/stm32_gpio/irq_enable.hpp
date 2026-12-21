#pragma once

#include <cstdint>

#include "stm32_device.h"

namespace stm32_gpio {

/// An interrupt at `priority`, its pending flag cleared, then enabled: how
/// the slave drivers (spi_v1_slave/, i2c_v1_slave/) turn on each of theirs.
/// Apart from irq_mask.hpp because it needs the NVIC calls, which not every
/// register-model test that builds the GPIO helper provides.
inline void enableIrq(int16_t irq, uint8_t priority) noexcept
{
    const auto n = static_cast<IRQn_Type>(irq);
    NVIC_SetPriority(n, priority);
    NVIC_ClearPendingIRQ(n);
    NVIC_EnableIRQ(n);
}

} // namespace stm32_gpio
