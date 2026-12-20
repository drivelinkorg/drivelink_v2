// The STM32F411's SPI units for the slave driver: SPI2 on DMA1, RX stream 3
// and TX stream 4, both channel 0 (RM0383 DMA1 request mapping), and the EXTI
// interrupts (lines 10-15 share EXTI15_10_IRQn).
#include "stm32_device.h"
#include "stm32_spi_slave/slave.hpp"

namespace stm32_spi_slave {
namespace {

uintptr_t address(volatile uint32_t &r) { return reinterpret_cast<uintptr_t>(&r); }

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    static const UnitInfo spi2{
        .unit = 2,
        .spi = SPI2_BASE,
        .dma = DMA1_BASE,
        .rx_stream = 3,
        .tx_stream = 4,
        .channel = 0,
        .rcc_enable = address(RCC->APB1ENR),
        .rcc_reset = address(RCC->APB1RSTR),
        .rcc_bit = RCC_APB1ENR_SPI2EN_Pos,
        .rcc_dma_enable = address(RCC->AHB1ENR),
        .rcc_dma_bit = RCC_AHB1ENR_DMA1EN_Pos,
        .spi_irq = SPI2_IRQn,
        .rx_irq = DMA1_Stream3_IRQn,
        .tx_irq = DMA1_Stream4_IRQn,
        .exti = EXTI_BASE,
        .syscfg = SYSCFG_BASE,
        .rcc_syscfg_enable = address(RCC->APB2ENR),
        .rcc_syscfg_bit = RCC_APB2ENR_SYSCFGEN_Pos,
    };
    static_assert(RCC_APB1ENR_SPI2EN_Pos == RCC_APB1RSTR_SPI2RST_Pos);
    static_assert(DMA1_Stream3_BASE == DMA1_BASE + 0x10U + 0x18U * 3U);
    static_assert(DMA1_Stream4_BASE == DMA1_BASE + 0x10U + 0x18U * 4U);
    return unit == 2U ? &spi2 : nullptr;
}

int16_t extiIrq(uint8_t line) noexcept
{
    if (line <= 4U) {
        return static_cast<int16_t>(EXTI0_IRQn + line);
    }
    if (line <= 9U) {
        return EXTI9_5_IRQn;
    }
    return line <= 15U ? static_cast<int16_t>(EXTI15_10_IRQn) : static_cast<int16_t>(-1);
}

} // namespace stm32_spi_slave
