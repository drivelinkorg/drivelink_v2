#pragma once

#include <cstdint>

#include "stm32_device.h"

namespace stm32_gpio {

/// PRIMASK for a scope of a few dozen cycles, restored as it was (nesting
/// is safe): a read-modify-write of a register an interrupt also writes, or
/// a hand-off against an interrupt. The STM32 drivers share it; it lives
/// here because every one of them already uses this library.
class IrqMask {
public:
    IrqMask() noexcept : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask &) = delete;
    IrqMask &operator=(const IrqMask &) = delete;

private:
    uint32_t m_primask;
};

} // namespace stm32_gpio
