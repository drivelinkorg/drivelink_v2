#pragma once

#include <cstdint>

namespace stm32_gpio {

/// A peripheral register at `address`: the unit tables of the slave drivers
/// (spi_v1_slave/, i2c_v1_slave/) and of tim/ give their RCC registers by address.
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

/// Read a register back, so the write before it has reached the peripheral.
inline void readBack(const volatile uint32_t &reg) noexcept
{
    const uint32_t value = reg;
    (void)value;
}

/// One unit's bit in its RCC enable and reset registers, for the drivers that
/// read every step back (i2c_v2/, spi_h7/, usart/, tim/). Call both with
/// interrupts masked: they are read-modify-writes of registers other units share.
struct UnitClock {
    volatile uint32_t &enable;
    volatile uint32_t &reset;
    uint8_t bit;

    /// The clock on, then a reset pulse: every register of the unit at its reset value.
    void enableAndReset() const noexcept
    {
        const uint32_t mask = 1U << bit;
        enable = enable | mask;
        readBack(enable);
        reset = reset | mask;
        readBack(reset);
        reset = reset & ~mask;
        readBack(reset);
    }

    void disable() const noexcept
    {
        enable = enable & ~(1U << bit);
        readBack(enable);
    }
};

} // namespace stm32_gpio
