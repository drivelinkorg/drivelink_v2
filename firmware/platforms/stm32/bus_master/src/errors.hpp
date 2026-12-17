#pragma once

#include "core_os/types.hpp"

/// The STM32 bus_master's error values: negative errno numbers, as the
/// STM32 drivers return them (stm32_i2c, stm32_spi, stm32_tim).
namespace stm32_bus {

inline constexpr core_os::Err kErrNoMem = -12;      ///< no slot record, or no free DMA buffer set
inline constexpr core_os::Err kErrBusy = -16;       ///< a unit another owner holds
inline constexpr core_os::Err kErrInvalidArg = -22; ///< a pin, unit, rate or slot the hardware can't serve

} // namespace stm32_bus
