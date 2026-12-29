#pragma once
// The STM32H723's rules that the model holds a driver to, from RM0468 Rev 3.
#include "../stm32_model/hw_rules.hpp"

namespace h7_model::rules {
using hw_rules::Rule;

inline constexpr Rule kClock{"rcc.clock", "RM0468 §8.5.10",
                             "A register access needs the unit's bus clock on; without it a write is ignored."};

inline constexpr Rule kSpiConfig{"spi.config-while-on", "RM0468 §55.11.1, §55.11.3, §55.11.4",
                                 "CFG2, and CFG1 but for RXDMAEN and TXDMAEN, are write protected while SPE=1."};
inline constexpr Rule kSpiTsize{"spi.tsize-while-on", "RM0468 §55.11.2", "TSIZE changes only with the SPI disabled."};
// The driver breaks these two. They go on with the change that fixes it (simulation/D-70).
inline constexpr Rule kSpiDmaStart{
    "spi.dma-start-order", "RM0468 §55.4.14",
    "A start with DMA goes in the order RXDMAEN, the RX and TX streams, TXDMAEN, SPE.", false};
inline constexpr Rule kSpiDmaClose{"spi.dma-close-order", "RM0468 §55.4.14, §15.3.19",
                                   "A close with DMA goes in the order streams off, SPE off, RXDMAEN and TXDMAEN off.",
                                   false};

inline constexpr Rule kDmaConfig{"dma.config-while-on", "RM0468 §15.3.19, §15.5.5 to §15.5.10",
                                 "A stream's setup may be written only once EN reads 0."};
inline constexpr Rule kDmaFlags{"dma.flags-before-enable", "RM0468 §15.3.19, §15.5.5",
                                "A stream's flags must be cleared before EN is set."};

inline constexpr Rule kI2cReset{"i2c.pe-low-time", "RM0468 §52.4.6",
                                "PE stays low for at least 3 APB cycles: write PE=0, check PE=0, write PE=1."};
inline constexpr Rule kI2cConfig{"i2c.config-while-on", "RM0468 §52.4.5, §52.7.1, §52.7.5",
                                 "TIMINGR, ANFOFF, DNF and NOSTRETCH change only with PE=0."};
inline constexpr Rule kI2cStart{"i2c.cr2-while-start", "RM0468 §52.7.2",
                                "The address, the direction and NBYTES don't change while START is set."};
inline constexpr Rule kI2cTxdr{"i2c.txdr-needs-txe", "RM0468 §52.7.11", "TXDR can be written only when TXE=1."};

inline constexpr Rule kTimSelect{"tim.ccxs-while-on", "RM0468 §43.4.7 to §43.4.10, §44.4.7 to §44.4.10",
                                 "A channel's CCxS bits are writable only while its CCxE=0."};
inline constexpr Rule kTimUpdate{"tim.update-before-start", "RM0468 §43.3.11, §44.3.9",
                                 "UG loads the preloaded registers before the counter starts."};
inline constexpr Rule kTimEncoder{"tim.encoder-setup", "RM0468 §43.3.22, §44.3.15",
                                  "In encoder mode ARR is set before the counter starts, and TIM1 and TIM8 have no prescaler."};

inline constexpr Rule kUsartConfig{"usart.config-while-on", "RM0468 §53.8.1 to §53.8.5, §53.8.14",
                                   "The frame, the FIFO mode, the baud rate and the prescaler change only with UE=0."};

} // namespace h7_model::rules
