#pragma once

#include <cstdint>

namespace stm32_gpio {

/// A peripheral register at `address`: the slave drivers' unit tables
/// (spi_v1_slave/, i2c_v1_slave/) give their RCC registers by address.
inline volatile uint32_t &reg(uintptr_t address) noexcept
{
    return *reinterpret_cast<volatile uint32_t *>(address);
}

/// The unit's RCC reset bit set then cleared: every register back to reset.
inline void resetPulse(uintptr_t reset, uint8_t bit) noexcept
{
    reg(reset) = reg(reset) | (1U << bit);
    reg(reset) = reg(reset) & ~(1U << bit);
}

/// The unit's clock on, read back so it is on before the first access, then
/// a reset pulse. Call it with interrupts masked: both are read-modify-writes
/// of registers other units share.
inline void enableAndReset(uintptr_t enable, uintptr_t reset, uint8_t bit) noexcept
{
    reg(enable) = reg(enable) | (1U << bit);
    const uint32_t on = reg(enable);
    (void)on;
    resetPulse(reset, bit);
}

} // namespace stm32_gpio
