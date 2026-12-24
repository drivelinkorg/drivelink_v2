// The STM32H72x/73x I2C units (RM0468; ST CMSIS stm32h723xx.h v1.10.8).
// I2C1/2/3/5 run on APB1 with the I2C1235SEL kernel clock; I2C4 sits in D3
// on APB4 with I2C4SEL.
#include "stm32_i2c/master.hpp"

#include <array>

#include "stm32_i2c/i2c_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_i2c {
namespace {

// The driver's own bit names against CMSIS.
static_assert(regs::kCr1Pe == I2C_CR1_PE);
static_assert(regs::kCr1Interrupts ==
              (I2C_CR1_TXIE | I2C_CR1_RXIE | I2C_CR1_NACKIE | I2C_CR1_STOPIE | I2C_CR1_TCIE | I2C_CR1_ERRIE));
static_assert(regs::kCr2SaddPos == I2C_CR2_SADD_Pos);
static_assert(regs::kCr2RdWrn == I2C_CR2_RD_WRN);
static_assert(regs::kCr2Start == I2C_CR2_START);
static_assert(regs::kCr2Stop == I2C_CR2_STOP);
static_assert(regs::kCr2NbytesPos == I2C_CR2_NBYTES_Pos && regs::kCr2Nbytes == I2C_CR2_NBYTES);
static_assert(regs::kCr2Reload == I2C_CR2_RELOAD);
static_assert(regs::kCr2Autoend == I2C_CR2_AUTOEND);
static_assert(regs::kIsrTxe == I2C_ISR_TXE && regs::kIsrTxis == I2C_ISR_TXIS && regs::kIsrRxne == I2C_ISR_RXNE);
static_assert(regs::kIsrNackf == I2C_ISR_NACKF && regs::kIsrStopf == I2C_ISR_STOPF);
static_assert(regs::kIsrTc == I2C_ISR_TC && regs::kIsrTcr == I2C_ISR_TCR);
static_assert(regs::kIsrBusy == I2C_ISR_BUSY);
static_assert(regs::kIsrBerr == I2C_ISR_BERR && regs::kIsrArlo == I2C_ISR_ARLO && regs::kIsrOvr == I2C_ISR_OVR);
static_assert(regs::kIcrNackcf == I2C_ICR_NACKCF && regs::kIcrStopcf == I2C_ICR_STOPCF);
static_assert(regs::kIcrBerrcf == I2C_ICR_BERRCF && regs::kIcrArlocf == I2C_ICR_ARLOCF);
static_assert(regs::kIcrOvrcf == I2C_ICR_OVRCF);
static_assert(regs::kIcrAll == (I2C_ICR_ADDRCF | I2C_ICR_NACKCF | I2C_ICR_STOPCF | I2C_ICR_BERRCF | I2C_ICR_ARLOCF |
                                I2C_ICR_OVRCF | I2C_ICR_PECCF | I2C_ICR_TIMOUTCF | I2C_ICR_ALERTCF));
static_assert(regs::kMaxChunk == (I2C_CR2_NBYTES >> I2C_CR2_NBYTES_Pos));
static_assert(RCC_APB1LRSTR_I2C1RST_Pos == RCC_APB1LENR_I2C1EN_Pos &&
              RCC_APB1LRSTR_I2C2RST_Pos == RCC_APB1LENR_I2C2EN_Pos &&
              RCC_APB1LRSTR_I2C3RST_Pos == RCC_APB1LENR_I2C3EN_Pos &&
              RCC_APB1LRSTR_I2C5RST_Pos == RCC_APB1LENR_I2C5EN_Pos &&
              RCC_APB4RSTR_I2C4RST_Pos == RCC_APB4ENR_I2C4EN_Pos,
              "the reset bit sits at the enable bit");

constexpr std::array<UnitInfo, 5> kUnits{{
    {.unit = 1, .base = I2C1_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_I2C1EN_Pos,
     .event_irq = I2C1_EV_IRQn, .error_irq = I2C1_ER_IRQn},
    {.unit = 2, .base = I2C2_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_I2C2EN_Pos,
     .event_irq = I2C2_EV_IRQn, .error_irq = I2C2_ER_IRQn},
    {.unit = 3, .base = I2C3_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_I2C3EN_Pos,
     .event_irq = I2C3_EV_IRQn, .error_irq = I2C3_ER_IRQn},
    {.unit = 4, .base = I2C4_BASE, .bus = Bus::Apb4, .enable_bit = RCC_APB4ENR_I2C4EN_Pos,
     .event_irq = I2C4_EV_IRQn, .error_irq = I2C4_ER_IRQn},
    {.unit = 5, .base = I2C5_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_I2C5EN_Pos,
     .event_irq = I2C5_EV_IRQn, .error_irq = I2C5_ER_IRQn},
}};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_i2c
