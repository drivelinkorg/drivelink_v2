#pragma once

#include <cstdint>

/// I2C v2 register bits the driver uses (RM0468 I2C register map; the same
/// IP as the F7, G4, L4 and H5). Named here, not taken from CMSIS, so the
/// register-shim tests can use them; `i2c_units_h72x.cpp` checks each
/// against the CMSIS name.
namespace stm32_i2c::regs {

inline constexpr uint32_t kCr1Pe = 1U << 0;
inline constexpr uint32_t kCr1Txie = 1U << 1;
inline constexpr uint32_t kCr1Rxie = 1U << 2;
inline constexpr uint32_t kCr1Nackie = 1U << 4;
inline constexpr uint32_t kCr1Stopie = 1U << 5;
inline constexpr uint32_t kCr1Tcie = 1U << 6;
inline constexpr uint32_t kCr1Errie = 1U << 7;
inline constexpr uint32_t kCr1Interrupts = kCr1Txie | kCr1Rxie | kCr1Nackie | kCr1Stopie | kCr1Tcie | kCr1Errie;

inline constexpr uint32_t kCr2SaddPos = 0;
inline constexpr uint32_t kCr2RdWrn = 1U << 10;
inline constexpr uint32_t kCr2Start = 1U << 13;
inline constexpr uint32_t kCr2Stop = 1U << 14;
inline constexpr uint32_t kCr2NbytesPos = 16;
inline constexpr uint32_t kCr2Nbytes = 0xFFU << kCr2NbytesPos;
inline constexpr uint32_t kCr2Reload = 1U << 24;
inline constexpr uint32_t kCr2Autoend = 1U << 25;

inline constexpr uint32_t kIsrTxe = 1U << 0;
inline constexpr uint32_t kIsrTxis = 1U << 1;
inline constexpr uint32_t kIsrRxne = 1U << 2;
inline constexpr uint32_t kIsrNackf = 1U << 4;
inline constexpr uint32_t kIsrStopf = 1U << 5;
inline constexpr uint32_t kIsrTc = 1U << 6;
inline constexpr uint32_t kIsrTcr = 1U << 7;
inline constexpr uint32_t kIsrBerr = 1U << 8;
inline constexpr uint32_t kIsrArlo = 1U << 9;
inline constexpr uint32_t kIsrOvr = 1U << 10;
inline constexpr uint32_t kIsrBusy = 1U << 15;

/// ICR clear bits sit at the ISR flag positions.
inline constexpr uint32_t kIcrNackcf = kIsrNackf;
inline constexpr uint32_t kIcrStopcf = kIsrStopf;
inline constexpr uint32_t kIcrBerrcf = kIsrBerr;
inline constexpr uint32_t kIcrArlocf = kIsrArlo;
inline constexpr uint32_t kIcrOvrcf = kIsrOvr;
inline constexpr uint32_t kIcrAll = 0x3F38U; ///< ADDR, NACK, STOP, BERR, ARLO, OVR, PEC, TIMOUT, ALERT

/// NBYTES holds at most 255 bytes; longer transfers use RELOAD.
inline constexpr uint32_t kMaxChunk = 255;

} // namespace stm32_i2c::regs
