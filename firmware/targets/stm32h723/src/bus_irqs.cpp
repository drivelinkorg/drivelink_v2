// The bus drivers' interrupt handlers (M11) and the UART host link's (M14).
// The bus drivers set each line to priority 6 when a unit opens (numerically
// above configMAX_SYSCALL_INTERRUPT_PRIORITY, 5, so they may notify a task)
// and disable it when the unit closes; TIM5, USB and the UART link stay at 5.

#include "stm32_i2c/master.hpp"
#include "stm32_spi/master.hpp"
#include "stm32_usart/usart.hpp"

extern "C" {

void I2C1_EV_IRQHandler() { stm32_i2c::eventIrq(1); }
void I2C1_ER_IRQHandler() { stm32_i2c::errorIrq(1); }
void I2C2_EV_IRQHandler() { stm32_i2c::eventIrq(2); }
void I2C2_ER_IRQHandler() { stm32_i2c::errorIrq(2); }
void I2C3_EV_IRQHandler() { stm32_i2c::eventIrq(3); }
void I2C3_ER_IRQHandler() { stm32_i2c::errorIrq(3); }
void I2C4_EV_IRQHandler() { stm32_i2c::eventIrq(4); }
void I2C4_ER_IRQHandler() { stm32_i2c::errorIrq(4); }
void I2C5_EV_IRQHandler() { stm32_i2c::eventIrq(5); }
void I2C5_ER_IRQHandler() { stm32_i2c::errorIrq(5); }

// SPI6 sits on BDMA and is refused (multi_controller/D-164), so it keeps the default handler.
void SPI1_IRQHandler() { stm32_spi::spiIrq(1); }
void SPI2_IRQHandler() { stm32_spi::spiIrq(2); }
void SPI3_IRQHandler() { stm32_spi::spiIrq(3); }
void SPI4_IRQHandler() { stm32_spi::spiIrq(4); }
void SPI5_IRQHandler() { stm32_spi::spiIrq(5); }

// The fixed stream pairs of the SPI unit table: SPI1 to SPI4 on DMA1
// streams 0 to 7, SPI5 on DMA2 streams 0 and 1.
void DMA1_Stream0_IRQHandler() { stm32_spi::dmaIrq(1, 0); }
void DMA1_Stream1_IRQHandler() { stm32_spi::dmaIrq(1, 1); }
void DMA1_Stream2_IRQHandler() { stm32_spi::dmaIrq(1, 2); }
void DMA1_Stream3_IRQHandler() { stm32_spi::dmaIrq(1, 3); }
void DMA1_Stream4_IRQHandler() { stm32_spi::dmaIrq(1, 4); }
void DMA1_Stream5_IRQHandler() { stm32_spi::dmaIrq(1, 5); }
void DMA1_Stream6_IRQHandler() { stm32_spi::dmaIrq(1, 6); }
void DMA1_Stream7_IRQHandler() { stm32_spi::dmaIrq(1, 7); }
void DMA2_Stream0_IRQHandler() { stm32_spi::dmaIrq(2, 0); }
void DMA2_Stream1_IRQHandler() { stm32_spi::dmaIrq(2, 1); }

// Every USART and UART of the unit table; one of them is the host link.
void USART1_IRQHandler() { stm32_usart::irq(1); }
void USART2_IRQHandler() { stm32_usart::irq(2); }
void USART3_IRQHandler() { stm32_usart::irq(3); }
void UART4_IRQHandler() { stm32_usart::irq(4); }
void UART5_IRQHandler() { stm32_usart::irq(5); }
void USART6_IRQHandler() { stm32_usart::irq(6); }
void UART7_IRQHandler() { stm32_usart::irq(7); }
void UART8_IRQHandler() { stm32_usart::irq(8); }
void UART9_IRQHandler() { stm32_usart::irq(9); }
void USART10_IRQHandler() { stm32_usart::irq(10); }

} // extern "C"
