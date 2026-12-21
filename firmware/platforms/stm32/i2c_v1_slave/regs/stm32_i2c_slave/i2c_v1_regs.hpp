#pragma once

#include <cstdint>

/// The I2C v1 register block (RM0383 §18.6.11). The target build uses this
/// plain layout; `units_f411.cpp` checks its offsets against CMSIS's
/// `I2C_TypeDef`. The register-model tests put their own header of this name
/// first on the include path, with registers that call into the test's bus
/// model (firmware/test/native/tests/stm32_i2c_v1_shim/).
namespace stm32_i2c_slave::regs {

struct Regs {
    volatile uint32_t CR1;
    volatile uint32_t CR2;
    volatile uint32_t OAR1;
    volatile uint32_t OAR2;
    volatile uint32_t DR;
    volatile uint32_t SR1;
    volatile uint32_t SR2;
    volatile uint32_t CCR;
    volatile uint32_t TRISE;
    volatile uint32_t FLTR;
};

} // namespace stm32_i2c_slave::regs
