#pragma once
// The STM32F411's rules that the models hold a driver to, from RM0383 Rev 4.
#include "../stm32_model/hw_rules.hpp"

namespace f4_model::rules {
using hw_rules::Rule;

inline constexpr Rule kClock{"rcc.clock", "RM0383 §2.1", "A peripheral's clock must be on before it is used."};

inline constexpr Rule kSpiConfig{"spi.config-while-on", "RM0383 §20.3.1, §20.5.1",
                                 "CPOL, CPHA, DFF and CRCEN change only with SPE=0."};
// The slave breaks this one. It goes on with the change that fixes it (simulation/D-70).
inline constexpr Rule kSpiDmaClose{"spi.dma-close-order", "RM0383 §9.3.17",
                                   "A DMA stream is switched off, and its EN reads 0, before its peripheral is disabled.",
                                   false};

inline constexpr Rule kDmaConfig{"dma.config-while-on", "RM0383 §9.3.17, §9.5.5 to §9.5.10",
                                 "A stream's setup may be written only once EN reads 0."};
inline constexpr Rule kDmaFlags{"dma.flags-before-enable", "RM0383 §9.3.17, §9.5.5",
                                "A stream's flags must be cleared before EN is set."};

inline constexpr Rule kTimSelect{"tim.ccxs-while-on", "RM0383 §12.4.7, §12.4.8, §13.4.7, §13.4.8",
                                 "A channel's CCxS bits are writable only while its CCxE=0."};
inline constexpr Rule kTimUpdate{"tim.update-before-start", "RM0383 §12.3.10, §13.3.9",
                                 "UG loads the preloaded registers before the counter starts."};
inline constexpr Rule kTimEncoder{"tim.encoder-setup", "RM0383 §12.3.16, §13.3.12",
                                  "In encoder mode ARR is set before the counter starts, and the prescaler is zero."};

inline constexpr Rule kI2cConfig{"i2c.config-while-on", "RM0383 §18.3.5, §18.6.8 to §18.6.10",
                                 "DNF, CCR and TRISE change only with PE=0."};
inline constexpr Rule kI2cSr2{"i2c.sr2-read", "RM0383 §18.6.7",
                              "SR2 is read only when ADDR is found set in SR1, or when STOPF is cleared."};

} // namespace f4_model::rules
