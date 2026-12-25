#pragma once
// A model of the STM32H7 registers the I2C v2 master touches. CR2, ISR,
// ICR, RXDR and TXDR call into the test's bus model (test_stm32_i2c_driver.cpp)
// on every read and write, so the model can act as the peripheral: clear
// flags on ICR, take bytes from TXDR, start a phase on CR2.START. A CR1 write
// calls it too, for the reset that clearing PE is.
#include <cstddef>
#include <cstdint>

#include "../stm32_irq_shim.hpp"

namespace i2c_shim {
enum class Reg : uint8_t { Cr2, Isr, Icr, Rxdr, Txdr };
/// The test defines these; `reg` points at the register inside its I2C_TypeDef.
uint32_t read(const void *reg, Reg which);
void write(void *reg, Reg which, uint32_t value);
} // namespace i2c_shim

namespace i2c_shim {
void writeCr1(void *reg, uint32_t value); ///< the test defines it, as `write`
} // namespace i2c_shim

/// Reads give a reference, because the driver reads CR1 back through one.
struct Cr1Reg {
    uint32_t value = 0;
    operator const uint32_t &() const { return value; }
    Cr1Reg &operator=(uint32_t v)
    {
        i2c_shim::writeCr1(this, v);
        return *this;
    }
};

struct I2C_TypeDef {
    Cr1Reg CR1;
    HookedReg<i2c_shim::Reg::Cr2> CR2;
    uint32_t OAR1 = 0;
    uint32_t OAR2 = 0;
    uint32_t TIMINGR = 0;
    uint32_t TIMEOUTR = 0;
    HookedReg<i2c_shim::Reg::Isr> ISR;
    HookedReg<i2c_shim::Reg::Icr> ICR;
    uint32_t PECR = 0;
    HookedReg<i2c_shim::Reg::Rxdr> RXDR;
    HookedReg<i2c_shim::Reg::Txdr> TXDR;
};

struct RCC_TypeDef {
    uint32_t APB1LENR = 0;
    uint32_t APB4ENR = 0;
    uint32_t APB1LRSTR = 0;
    uint32_t APB4RSTR = 0;
};

namespace i2c_shim {
extern RCC_TypeDef rcc;
} // namespace i2c_shim

#define RCC (&i2c_shim::rcc)
