// The STM32H72x/73x USART and UART units (RM0468; ST CMSIS stm32h723xx.h
// v1.10.8). USART2/3 and UART4/5/7/8 run on APB1 with the USART234578SEL
// kernel clock (USART28SEL in CMSIS); USART1/6/10 and UART9 on APB2 with
// USART16910SEL. Every one has the FIFOs and the receiver timeout; LPUART1
// is not a link unit.
#include "stm32_usart/usart.hpp"

#include <array>

#include "stm32_usart/usart_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_usart {
namespace {

// The driver's own bit names against CMSIS.
static_assert(regs::kCr1Ue == USART_CR1_UE && regs::kCr1Re == USART_CR1_RE && regs::kCr1Te == USART_CR1_TE);
static_assert(regs::kCr1Over8 == USART_CR1_OVER8 && regs::kCr1Rtoie == USART_CR1_RTOIE);
static_assert(regs::kCr1Fifoen == USART_CR1_FIFOEN);
static_assert(regs::kCr2Rtoen == USART_CR2_RTOEN);
static_assert(regs::kCr3Eie == USART_CR3_EIE && regs::kCr3Txftie == USART_CR3_TXFTIE);
static_assert(regs::kCr3Rxftie == USART_CR3_RXFTIE);
static_assert(regs::kCr3RxftcfgPos == USART_CR3_RXFTCFG_Pos && regs::kCr3TxftcfgPos == USART_CR3_TXFTCFG_Pos);
static_assert((regs::kFifoHalf << regs::kCr3RxftcfgPos) == USART_CR3_RXFTCFG_1);
static_assert((regs::kFifoEmpty << regs::kCr3TxftcfgPos) == (USART_CR3_TXFTCFG_2 | USART_CR3_TXFTCFG_0));
static_assert(regs::kIsrPe == USART_ISR_PE && regs::kIsrFe == USART_ISR_FE && regs::kIsrNe == USART_ISR_NE);
static_assert(regs::kIsrOre == USART_ISR_ORE && regs::kIsrRxfne == USART_ISR_RXNE_RXFNE);
static_assert(regs::kIsrTc == USART_ISR_TC && regs::kIsrTxfnf == USART_ISR_TXE_TXFNF);
static_assert(regs::kIsrRtof == USART_ISR_RTOF);
static_assert(regs::kIcrPecf == USART_ICR_PECF && regs::kIcrFecf == USART_ICR_FECF);
static_assert(regs::kIcrNecf == USART_ICR_NECF && regs::kIcrOrecf == USART_ICR_ORECF);
static_assert(regs::kIcrRtocf == USART_ICR_RTOCF && regs::kIcrTccf == USART_ICR_TCCF);
static_assert(regs::kIcrAll == (USART_ICR_PECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_ORECF |
                                USART_ICR_IDLECF | USART_ICR_TXFECF | USART_ICR_TCCF | USART_ICR_TCBGTCF |
                                USART_ICR_LBDCF | USART_ICR_CTSCF | USART_ICR_RTOCF | USART_ICR_EOBCF |
                                USART_ICR_UDRCF | USART_ICR_CMCF | USART_ICR_WUCF));
static_assert(regs::kRqrRxfrq == USART_RQR_RXFRQ && regs::kRqrTxfrq == USART_RQR_TXFRQ);
static_assert(RCC_APB1LRSTR_USART2RST_Pos == RCC_APB1LENR_USART2EN_Pos &&
              RCC_APB1LRSTR_USART3RST_Pos == RCC_APB1LENR_USART3EN_Pos &&
              RCC_APB1LRSTR_UART4RST_Pos == RCC_APB1LENR_UART4EN_Pos &&
              RCC_APB1LRSTR_UART5RST_Pos == RCC_APB1LENR_UART5EN_Pos &&
              RCC_APB1LRSTR_UART7RST_Pos == RCC_APB1LENR_UART7EN_Pos &&
              RCC_APB1LRSTR_UART8RST_Pos == RCC_APB1LENR_UART8EN_Pos &&
              RCC_APB2RSTR_USART1RST_Pos == RCC_APB2ENR_USART1EN_Pos &&
              RCC_APB2RSTR_USART6RST_Pos == RCC_APB2ENR_USART6EN_Pos &&
              RCC_APB2RSTR_UART9RST_Pos == RCC_APB2ENR_UART9EN_Pos &&
              RCC_APB2RSTR_USART10RST_Pos == RCC_APB2ENR_USART10EN_Pos,
              "the reset bit sits at the enable bit");

constexpr std::array<UnitInfo, 10> kUnits{{
    {.unit = 1, .base = USART1_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_USART1EN_Pos, .irq = USART1_IRQn},
    {.unit = 2, .base = USART2_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_USART2EN_Pos, .irq = USART2_IRQn},
    {.unit = 3, .base = USART3_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_USART3EN_Pos, .irq = USART3_IRQn},
    {.unit = 4, .base = UART4_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_UART4EN_Pos, .irq = UART4_IRQn},
    {.unit = 5, .base = UART5_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_UART5EN_Pos, .irq = UART5_IRQn},
    {.unit = 6, .base = USART6_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_USART6EN_Pos, .irq = USART6_IRQn},
    {.unit = 7, .base = UART7_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_UART7EN_Pos, .irq = UART7_IRQn},
    {.unit = 8, .base = UART8_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_UART8EN_Pos, .irq = UART8_IRQn},
    {.unit = 9, .base = UART9_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_UART9EN_Pos, .irq = UART9_IRQn},
    {.unit = 10, .base = USART10_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_USART10EN_Pos,
     .irq = USART10_IRQn},
}};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_usart

namespace {
// Planted for the gate of static_analysis Q5a; the next commit removes it.
[[maybe_unused]] long long plantedFinding(unsigned count) { return 4U * count; }
} // namespace
