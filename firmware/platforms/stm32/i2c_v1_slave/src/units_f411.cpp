// The STM32F411's I2C units for the target driver: I2C1..I2C3 on APB1, with
// their RCC bits and event/error interrupts (RM0383 §6.3.7, §6.3.11, Table 37),
// and the driver's register layout and bit names checked against CMSIS.
#include <cstddef>

#include "stm32_device.h"
#include "stm32_i2c_slave/i2c_v1_bits.hpp"
#include "stm32_i2c_slave/i2c_v1_regs.hpp"
#include "stm32_i2c_slave/slave.hpp"

namespace stm32_i2c_slave {
namespace {

uintptr_t address(volatile uint32_t &r) { return reinterpret_cast<uintptr_t>(&r); }

using regs::Regs;
static_assert(sizeof(Regs) == sizeof(I2C_TypeDef));
static_assert(offsetof(Regs, CR1) == offsetof(I2C_TypeDef, CR1));
static_assert(offsetof(Regs, CR2) == offsetof(I2C_TypeDef, CR2));
static_assert(offsetof(Regs, OAR1) == offsetof(I2C_TypeDef, OAR1));
static_assert(offsetof(Regs, OAR2) == offsetof(I2C_TypeDef, OAR2));
static_assert(offsetof(Regs, DR) == offsetof(I2C_TypeDef, DR));
static_assert(offsetof(Regs, SR1) == offsetof(I2C_TypeDef, SR1));
static_assert(offsetof(Regs, SR2) == offsetof(I2C_TypeDef, SR2));
static_assert(offsetof(Regs, FLTR) == offsetof(I2C_TypeDef, FLTR));

static_assert(bits::kCr1Pe == I2C_CR1_PE);
static_assert(bits::kCr1Engc == I2C_CR1_ENGC);
static_assert(bits::kCr1Nostretch == I2C_CR1_NOSTRETCH);
static_assert(bits::kCr1Ack == I2C_CR1_ACK);
static_assert(bits::kCr1Swrst == I2C_CR1_SWRST);
static_assert(bits::kCr2FreqMask == I2C_CR2_FREQ);
static_assert(bits::kCr2Iterren == I2C_CR2_ITERREN);
static_assert(bits::kCr2Itevten == I2C_CR2_ITEVTEN);
static_assert(bits::kCr2Itbufen == I2C_CR2_ITBUFEN);
static_assert(bits::kOar1AddPos == I2C_OAR1_ADD1_Pos && (0x7FU << bits::kOar1AddPos) == I2C_OAR1_ADD1_7);
static_assert(bits::kOar1Bit14 == (1U << 14) && I2C_OAR1_ADDMODE == (1U << 15));
static_assert(bits::kSr1Addr == I2C_SR1_ADDR);
static_assert(bits::kSr1Btf == I2C_SR1_BTF);
static_assert(bits::kSr1Stopf == I2C_SR1_STOPF);
static_assert(bits::kSr1Rxne == I2C_SR1_RXNE);
static_assert(bits::kSr1Txe == I2C_SR1_TXE);
static_assert(bits::kSr1Berr == I2C_SR1_BERR);
static_assert(bits::kSr1Arlo == I2C_SR1_ARLO);
static_assert(bits::kSr1Af == I2C_SR1_AF);
static_assert(bits::kSr1Ovr == I2C_SR1_OVR);
static_assert(bits::kSr1ClearableMask == (I2C_SR1_BERR | I2C_SR1_ARLO | I2C_SR1_AF | I2C_SR1_OVR | I2C_SR1_PECERR |
                                          I2C_SR1_TIMEOUT | I2C_SR1_SMBALERT));
static_assert(bits::kSr2Busy == I2C_SR2_BUSY);
static_assert(bits::kSr2Tra == I2C_SR2_TRA);
static_assert(bits::kFltrDnfMask == I2C_FLTR_DNF);
static_assert(bits::kFltrAnoff == I2C_FLTR_ANOFF);
static_assert(RCC_APB1ENR_I2C1EN_Pos == RCC_APB1RSTR_I2C1RST_Pos);
static_assert(RCC_APB1ENR_I2C2EN_Pos == RCC_APB1RSTR_I2C2RST_Pos);
static_assert(RCC_APB1ENR_I2C3EN_Pos == RCC_APB1RSTR_I2C3RST_Pos);

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    static const UnitInfo units[3]{
        {.unit = 1,
         .base = I2C1_BASE,
         .rcc_enable = address(RCC->APB1ENR),
         .rcc_reset = address(RCC->APB1RSTR),
         .rcc_bit = RCC_APB1ENR_I2C1EN_Pos,
         .ev_irq = I2C1_EV_IRQn,
         .er_irq = I2C1_ER_IRQn},
        {.unit = 2,
         .base = I2C2_BASE,
         .rcc_enable = address(RCC->APB1ENR),
         .rcc_reset = address(RCC->APB1RSTR),
         .rcc_bit = RCC_APB1ENR_I2C2EN_Pos,
         .ev_irq = I2C2_EV_IRQn,
         .er_irq = I2C2_ER_IRQn},
        {.unit = 3,
         .base = I2C3_BASE,
         .rcc_enable = address(RCC->APB1ENR),
         .rcc_reset = address(RCC->APB1RSTR),
         .rcc_bit = RCC_APB1ENR_I2C3EN_Pos,
         .ev_irq = I2C3_EV_IRQn,
         .er_irq = I2C3_ER_IRQn},
    };
    return unit >= 1U && unit <= 3U ? &units[unit - 1U] : nullptr;
}

} // namespace stm32_i2c_slave
