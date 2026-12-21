// The STM32F411's I2C unit for the target driver: I2C2 on APB1 (the aux's
// PB10/PB3, aux_controller/D-12), with its RCC bit and event and error interrupts (RM0383
// §6.3.7, §6.3.11, Table 37), and the driver's register layout and bit names
// checked against CMSIS.
#include <array>
#include <cstddef>

#include "stm32_device.h"
#include "stm32_i2c_slave/i2c_v1_bits.hpp"
#include "stm32_i2c_slave/i2c_v1_regs.hpp"
#include "stm32_i2c_slave/slave.hpp"

namespace stm32_i2c_slave {
namespace {

uintptr_t address(volatile uint32_t &r) { return reinterpret_cast<uintptr_t>(&r); }

// Ten 32-bit registers in RM0383's order: the size and three offsets pin the
// layout down.
using regs::Regs;
static_assert(sizeof(Regs) == sizeof(I2C_TypeDef) && offsetof(Regs, DR) == offsetof(I2C_TypeDef, DR) &&
              offsetof(Regs, SR1) == offsetof(I2C_TypeDef, SR1) && offsetof(Regs, FLTR) == offsetof(I2C_TypeDef, FLTR));

// The driver's own bit names against CMSIS, pair by pair.
constexpr std::array kOurs{bits::kCr1Pe,        bits::kCr1Engc,     bits::kCr1Nostretch, bits::kCr1Ack,
                           bits::kCr1Swrst,     bits::kCr2FreqMask, bits::kCr2Iterren,   bits::kCr2Itevten,
                           bits::kCr2Itbufen,   bits::kSr1Addr,     bits::kSr1Btf,       bits::kSr1Stopf,
                           bits::kSr1Rxne,      bits::kSr1Txe,      bits::kSr1Berr,      bits::kSr1Arlo,
                           bits::kSr1Af,        bits::kSr1Ovr,      bits::kSr2Busy,      bits::kSr2Tra,
                           bits::kFltrDnfMask,  bits::kFltrAnoff};
constexpr std::array<uint32_t, kOurs.size()> kCmsis{
    I2C_CR1_PE,    I2C_CR1_ENGC,  I2C_CR1_NOSTRETCH, I2C_CR1_ACK,   I2C_CR1_SWRST,  I2C_CR2_FREQ,
    I2C_CR2_ITERREN, I2C_CR2_ITEVTEN, I2C_CR2_ITBUFEN, I2C_SR1_ADDR,  I2C_SR1_BTF,    I2C_SR1_STOPF,
    I2C_SR1_RXNE,  I2C_SR1_TXE,   I2C_SR1_BERR,      I2C_SR1_ARLO,  I2C_SR1_AF,     I2C_SR1_OVR,
    I2C_SR2_BUSY,  I2C_SR2_TRA,   I2C_FLTR_DNF,      I2C_FLTR_ANOFF};
static_assert(kOurs == kCmsis);
static_assert(bits::kOar1AddPos == I2C_OAR1_ADD1_Pos && (0x7FU << bits::kOar1AddPos) == I2C_OAR1_ADD1_7 &&
              bits::kOar1Bit14 == (1U << 14) && I2C_OAR1_ADDMODE == (1U << 15));
static_assert(bits::kSr1ClearableMask == (I2C_SR1_BERR | I2C_SR1_ARLO | I2C_SR1_AF | I2C_SR1_OVR | I2C_SR1_PECERR |
                                          I2C_SR1_TIMEOUT | I2C_SR1_SMBALERT));
static_assert(RCC_APB1ENR_I2C2EN_Pos == RCC_APB1RSTR_I2C2RST_Pos, "the reset bit sits at the enable bit");

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    static const UnitInfo i2c2{
        .unit = 2,
        .base = I2C2_BASE,
        .rcc_enable = address(RCC->APB1ENR),
        .rcc_reset = address(RCC->APB1RSTR),
        .rcc_bit = RCC_APB1ENR_I2C2EN_Pos,
        .ev_irq = I2C2_EV_IRQn,
        .er_irq = I2C2_ER_IRQn,
    };
    return unit == 2U ? &i2c2 : nullptr;
}

} // namespace stm32_i2c_slave
