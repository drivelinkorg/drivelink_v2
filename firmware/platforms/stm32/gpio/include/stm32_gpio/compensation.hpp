#pragma once

namespace stm32_gpio {

/// Turn the chip's I/O compensation cell on: the ratings of the fast output speeds need it
/// (pin_drive/D-10). It adjusts the edges of every pin and stays on until reset. Idempotent, safe
/// from any task, and returns without waiting for the cell's ready flag. The supply must be
/// 2.7 V to 3.6 V.
void enableCompensation() noexcept;

} // namespace stm32_gpio
