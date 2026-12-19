#pragma once

#include <cstdint>

/// TIM register bits the driver uses, from RM0468's TIM1/TIM8 and TIM2..TIM5
/// register maps (the same on the F4 and G4 TIM v2 IP, except that the F4's
/// OCxM has no bit 3: CCMR bit 16/24 is reserved there, and the driver only
/// writes it as 0). Named here, not taken from CMSIS, so the register-shim
/// tests can use them; each `tim_units_<line>.cpp` checks them against the
/// CMSIS names.
namespace stm32_tim::regs {

inline constexpr uint32_t kCr1Cen = 1U << 0;
inline constexpr uint32_t kCr1Arpe = 1U << 7;
inline constexpr uint32_t kCr1CkdPos = 8;
inline constexpr uint32_t kEgrUg = 1U << 0;
inline constexpr uint32_t kCr2Ccpc = 1U << 0;
inline constexpr uint32_t kBdtrMoe = 1U << 15;
/// SMCR.SMS = 0011: encoder mode 3, counting on both TI1FP1 and TI2FP2 edges.
inline constexpr uint32_t kSmsEncoderX4 = 3U;

/// OCxM values (4 bits; bit 3 sits at CCMR bit 16 or 24).
inline constexpr uint32_t kOcForceInactive = 0b0100U;
inline constexpr uint32_t kOcPwm1 = 0b0110U;

/// A channel's byte in its CCMR register: CH1/CH3 at bit 0, CH2/CH4 at bit 8.
constexpr uint32_t ccmrShift(uint8_t channel) noexcept { return ((channel - 1U) % 2U) * 8U; }

/// OCxM[2:0] at bits 6:4 and OCxM[3] at bit 16 of the channel's half.
constexpr uint32_t ocModeMask(uint8_t channel) noexcept
{
    return (0x7U << (4U + ccmrShift(channel))) | (1U << (16U + ccmrShift(channel)));
}

constexpr uint32_t ocModeBits(uint8_t channel, uint32_t mode) noexcept
{
    return ((mode & 0x7U) << (4U + ccmrShift(channel))) | (((mode >> 3U) & 1U) << (16U + ccmrShift(channel)));
}

/// OCxPE: CCRx preloaded (applied at the update event).
constexpr uint32_t ocPreload(uint8_t channel) noexcept { return 1U << (3U + ccmrShift(channel)); }

/// Every bit of a channel in its CCMR register (output or input layout).
constexpr uint32_t channelMask(uint8_t channel) noexcept
{
    return (0xFFU << ccmrShift(channel)) | (1U << (16U + ccmrShift(channel)));
}

/// CCxS = 01: input, ICx mapped on TIx.
constexpr uint32_t icInputTi(uint8_t channel) noexcept { return 1U << ccmrShift(channel); }

/// ICxF at bits 7:4 of the channel's half.
constexpr uint32_t icFilter(uint8_t channel, uint8_t icf) noexcept
{
    return (static_cast<uint32_t>(icf) & 0xFU) << (4U + ccmrShift(channel));
}

/// CCxE, CCxP, CCxNE and CCxNP of a channel in CCER.
constexpr uint32_t ccerMask(uint8_t channel) noexcept { return 0xFU << (4U * (channel - 1U)); }
constexpr uint32_t ccerEnable(uint8_t channel) noexcept { return 1U << (4U * (channel - 1U)); }

} // namespace stm32_tim::regs
