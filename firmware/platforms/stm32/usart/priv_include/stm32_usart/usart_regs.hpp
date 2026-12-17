#pragma once

#include <cstdint>

/// USART register bits the driver uses (RM0468 USART register map, FIFO
/// mode). Named here, not taken from CMSIS, so the register-shim tests can
/// use them; `usart_units_h72x.cpp` checks each against the CMSIS name.
namespace stm32_usart::regs {

inline constexpr uint32_t kCr1Ue = 1U << 0;
inline constexpr uint32_t kCr1Re = 1U << 2;
inline constexpr uint32_t kCr1Te = 1U << 3;
inline constexpr uint32_t kCr1Over8 = 1U << 15;
inline constexpr uint32_t kCr1Rtoie = 1U << 26;
inline constexpr uint32_t kCr1Fifoen = 1U << 29;

inline constexpr uint32_t kCr2Rtoen = 1U << 23;

inline constexpr uint32_t kCr3Eie = 1U << 0;
inline constexpr uint32_t kCr3Txftie = 1U << 23;
inline constexpr uint32_t kCr3RxftcfgPos = 25;
inline constexpr uint32_t kCr3Rxftie = 1U << 28;
inline constexpr uint32_t kCr3TxftcfgPos = 29;

/// RXFTCFG / TXFTCFG codes (RM0468): 1/8, 1/4, 1/2, 3/4, 7/8, full or empty.
inline constexpr uint32_t kFifoHalf = 0b010;
inline constexpr uint32_t kFifoEmpty = 0b101; ///< TXFTCFG: the TXFIFO is empty
inline constexpr uint32_t kFifoDepth = 16;

inline constexpr uint32_t kIsrPe = 1U << 0;
inline constexpr uint32_t kIsrFe = 1U << 1;
inline constexpr uint32_t kIsrNe = 1U << 2;
inline constexpr uint32_t kIsrOre = 1U << 3;
inline constexpr uint32_t kIsrRxfne = 1U << 5; ///< RXNE_RXFNE
inline constexpr uint32_t kIsrTc = 1U << 6;
inline constexpr uint32_t kIsrTxfnf = 1U << 7; ///< TXE_TXFNF
inline constexpr uint32_t kIsrRtof = 1U << 11;
inline constexpr uint32_t kIsrLineErrors = kIsrPe | kIsrFe | kIsrNe;

/// ICR clear bits sit at the ISR flag positions for these.
inline constexpr uint32_t kIcrPecf = kIsrPe;
inline constexpr uint32_t kIcrFecf = kIsrFe;
inline constexpr uint32_t kIcrNecf = kIsrNe;
inline constexpr uint32_t kIcrOrecf = kIsrOre;
inline constexpr uint32_t kIcrRtocf = kIsrRtof;
inline constexpr uint32_t kIcrTccf = kIsrTc;
inline constexpr uint32_t kIcrAll = 0x0012'3BFFU; ///< every clear bit RM0468 defines
/// What open() clears: every flag but TC, which is set out of reset and stays
/// set until a TDR write, so txIdle() holds before anything is sent.
inline constexpr uint32_t kIcrOpen = kIcrAll & ~kIcrTccf;

inline constexpr uint32_t kRqrRxfrq = 1U << 3; ///< flush the RXFIFO
inline constexpr uint32_t kRqrTxfrq = 1U << 4; ///< flush the TXFIFO

} // namespace stm32_usart::regs
