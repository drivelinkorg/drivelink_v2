#pragma once

#include <cstdint>

/// I2C v1 register bits the target driver uses (RM0383 §18.6, the same IP as
/// the F1, F2 and L1). Named here, not taken from CMSIS, so the register-model
/// tests can use them; `units_f411.cpp` checks each against the CMSIS name.
namespace stm32_i2c_slave::bits {

// One declaration per register, its bits as masks.
inline constexpr uint32_t kCr1Pe = 1U << 0, kCr1Engc = 1U << 6, kCr1Nostretch = 1U << 7, kCr1Ack = 1U << 10,
                          kCr1Swrst = 1U << 15;
inline constexpr uint32_t kCr2FreqMask = 0x3FU, kCr2Iterren = 1U << 8, kCr2Itevten = 1U << 9,
                          kCr2Itbufen = 1U << 10;
/// OAR1: ADD[7:1] at bits 7:1 (`kOar1AddPos`, a position), ADDMODE (bit 15)
/// 0 for 7-bit; bit 14 "should always be kept at 1 by software" (RM0383
/// §18.6.3).
inline constexpr uint32_t kOar1AddPos = 1, kOar1Bit14 = 1U << 14;
inline constexpr uint32_t kSr1Addr = 1U << 1, kSr1Btf = 1U << 2, kSr1Stopf = 1U << 4, kSr1Rxne = 1U << 6,
                          kSr1Txe = 1U << 7, kSr1Berr = 1U << 8, kSr1Arlo = 1U << 9, kSr1Af = 1U << 10,
                          kSr1Ovr = 1U << 11;
/// The SR1 flags cleared by writing 0 (rc_w0): BERR, ARLO, AF, OVR, PECERR,
/// TIMEOUT, SMBALERT. Writing 1 to them, or to any read-only bit, changes
/// nothing.
inline constexpr uint32_t kSr1ClearableMask = 0xDF00U;
inline constexpr uint32_t kSr2Busy = 1U << 1, kSr2Tra = 1U << 2;
inline constexpr uint32_t kFltrDnfMask = 0xFU, kFltrAnoff = 1U << 4;

} // namespace stm32_i2c_slave::bits
