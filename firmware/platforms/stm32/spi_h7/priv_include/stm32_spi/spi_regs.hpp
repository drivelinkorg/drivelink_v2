#pragma once

#include <cstdint>

/// SPI (H7 IP), DMA stream and DMAMUX bits the driver uses (RM0468 register
/// maps). Named here, not taken from CMSIS, so the register-shim tests can
/// use them; `spi_units_h72x.cpp` checks each against the CMSIS name.
namespace stm32_spi::regs {

inline constexpr uint32_t kCr1Spe = 1U << 0;
inline constexpr uint32_t kCr1Cstart = 1U << 9;
inline constexpr uint32_t kCr1Ssi = 1U << 12;

inline constexpr uint32_t kCfg1DsizePos = 0;
inline constexpr uint32_t kCfg1FthlvPos = 5;
inline constexpr uint32_t kCfg1Rxdmaen = 1U << 14;
inline constexpr uint32_t kCfg1Txdmaen = 1U << 15;
inline constexpr uint32_t kCfg1CrcsizePos = 16;
inline constexpr uint32_t kCfg1MbrPos = 28;
/// 8-bit frames, a one-frame FIFO threshold, and CRCSIZE at its reset value
/// (ES0491 §2.21.4: keep CRCSIZE at the default).
inline constexpr uint32_t kCfg1Base = (7U << kCfg1DsizePos) | (0U << kCfg1FthlvPos) | (7U << kCfg1CrcsizePos);

inline constexpr uint32_t kCfg2Master = 1U << 22;
inline constexpr uint32_t kCfg2Cpha = 1U << 24;
inline constexpr uint32_t kCfg2Cpol = 1U << 25;
inline constexpr uint32_t kCfg2Ssm = 1U << 26;
inline constexpr uint32_t kCfg2Afcntr = 1U << 31;
/// Full duplex master, software slave select (SSI keeps MODF away), and the
/// pins kept driven while SPE is 0 (AFCNTR), so SCK holds its idle level
/// between transfers.
inline constexpr uint32_t kCfg2Base = kCfg2Master | kCfg2Ssm | kCfg2Afcntr;

inline constexpr uint32_t kIerEotie = 1U << 3;

inline constexpr uint32_t kSrEot = 1U << 3;
inline constexpr uint32_t kSrTxtf = 1U << 4;

inline constexpr uint32_t kIfcrEotc = 1U << 3;
inline constexpr uint32_t kIfcrTxtfc = 1U << 4;
inline constexpr uint32_t kIfcrAll = 0xFF8U; ///< EOTC through SUSPC

inline constexpr uint32_t kTsizeMax = 0xFFFFU;

// DMA stream CR.
inline constexpr uint32_t kDmaEn = 1U << 0;
inline constexpr uint32_t kDmaTeie = 1U << 2;
inline constexpr uint32_t kDmaDirMemToPeriph = 1U << 6;
inline constexpr uint32_t kDmaMinc = 1U << 10;
inline constexpr uint32_t kDmaPlHigh = 2U << 16;

/// The six-bit flag group of each stream in LISR/HISR (and LIFCR/HIFCR):
/// streams 0-3 in the low registers, 4-7 in the high, at these shifts.
inline constexpr uint8_t kDmaFlagShift[4] = {0, 6, 16, 22};
inline constexpr uint32_t kDmaFlagsAll = 0x3DU;  ///< FEIF, DMEIF, TEIF, HTIF, TCIF
inline constexpr uint32_t kDmaFlagTe = 1U << 3;

} // namespace stm32_spi::regs
