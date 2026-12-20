#pragma once

#include <cstdint>

/// I2C v1 register bits the target driver uses (RM0383 §18.6, the same IP as
/// the F1, F2 and L1). Named here, not taken from CMSIS, so the register-model
/// tests can use them; `units_f411.cpp` checks each against the CMSIS name.
namespace stm32_i2c_slave::bits {

inline constexpr uint32_t kCr1Pe = 1U << 0;
inline constexpr uint32_t kCr1Engc = 1U << 6;
inline constexpr uint32_t kCr1Nostretch = 1U << 7;
inline constexpr uint32_t kCr1Ack = 1U << 10;
inline constexpr uint32_t kCr1Swrst = 1U << 15;

inline constexpr uint32_t kCr2FreqMask = 0x3FU;
inline constexpr uint32_t kCr2Iterren = 1U << 8;
inline constexpr uint32_t kCr2Itevten = 1U << 9;
inline constexpr uint32_t kCr2Itbufen = 1U << 10;

/// OAR1: ADD[7:1] at bits 7:1, ADDMODE (bit 15) 0 for 7-bit; bit 14 "should
/// always be kept at 1 by software" (RM0383 §18.6.3).
inline constexpr uint32_t kOar1AddPos = 1;
inline constexpr uint32_t kOar1Bit14 = 1U << 14;

inline constexpr uint32_t kSr1Addr = 1U << 1;
inline constexpr uint32_t kSr1Btf = 1U << 2;
inline constexpr uint32_t kSr1Stopf = 1U << 4;
inline constexpr uint32_t kSr1Rxne = 1U << 6;
inline constexpr uint32_t kSr1Txe = 1U << 7;
inline constexpr uint32_t kSr1Berr = 1U << 8;
inline constexpr uint32_t kSr1Arlo = 1U << 9;
inline constexpr uint32_t kSr1Af = 1U << 10;
inline constexpr uint32_t kSr1Ovr = 1U << 11;
/// The flags cleared by writing 0 (rc_w0): BERR, ARLO, AF, OVR, PECERR,
/// TIMEOUT, SMBALERT. Writing 1 to them, or to any read-only bit, changes
/// nothing.
inline constexpr uint32_t kSr1ClearableMask = 0xDF00U;

inline constexpr uint32_t kSr2Busy = 1U << 1;
inline constexpr uint32_t kSr2Tra = 1U << 2;

inline constexpr uint32_t kFltrDnfMask = 0xFU;
inline constexpr uint32_t kFltrAnoff = 1U << 4;

} // namespace stm32_i2c_slave::bits
