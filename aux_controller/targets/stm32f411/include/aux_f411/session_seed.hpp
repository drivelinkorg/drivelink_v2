#pragma once

/// The F411 aux's session id without an RNG (aux_controller/D-13): a hash of start-up noise
/// (the low bits of several ADC conversions of the temperature sensor and
/// VREFINT, the cycles the crystal and PLL took to start, the TIM5
/// microsecond count when USB started) and the UID, fed to
/// aux_common::nextSessionId() with the last boot's id. That id lives in a
/// magic-checked word of the block the app and the bootloader share at the
/// top of SRAM (src/shared_region.hpp), which survives NRST, IWDG and
/// software resets (as the S3's RTC_NOINIT); after power-on its magic is
/// garbage and the previous id counts as none. The bootloader takes a new id
/// too when it holds (no ADC noise there). Pure: tested natively.

#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/aux_common/identity.hpp"

namespace aux_f411 {

struct SessionNoise {
    std::span<const uint16_t> adc;  ///< raw conversions, temperature sensor and VREFINT
    uint32_t clock_cycles = 0;      ///< DWT cycles from reset through the clock start-up
    uint32_t usb_start_us = 0;      ///< TIM5 µs when USB started
    std::span<const uint8_t> uid;   ///< the 12-byte UID
};

namespace detail {

constexpr uint32_t kFnvOffset = 2166136261U;
constexpr uint32_t kFnvPrime = 16777619U;

constexpr uint32_t fnvByte(uint32_t h, uint8_t byte) { return (h ^ byte) * kFnvPrime; }

constexpr uint32_t fnvWord(uint32_t h, uint32_t word)
{
    for (unsigned i = 0; i < 4U; ++i) {
        h = fnvByte(h, static_cast<uint8_t>(word >> (8U * i)));
    }
    return h;
}

/// MurmurHash3's finalizer: every input bit reaches every output bit, so a
/// single ADC LSB changes both halves of the result.
constexpr uint32_t fmix(uint32_t h)
{
    h ^= h >> 16U;
    h *= 0x85EBCA6BU;
    h ^= h >> 13U;
    h *= 0xC2B2AE35U;
    h ^= h >> 16U;
    return h;
}

} // namespace detail

/// 32 well-mixed bits from the noise.
constexpr uint32_t mixSessionNoise(const SessionNoise &noise)
{
    uint32_t h = detail::kFnvOffset;
    for (const uint16_t sample : noise.adc) {
        h = detail::fnvByte(h, static_cast<uint8_t>(sample));
        h = detail::fnvByte(h, static_cast<uint8_t>(sample >> 8U));
    }
    h = detail::fnvWord(h, noise.clock_cycles);
    h = detail::fnvWord(h, noise.usb_start_us);
    for (const uint8_t b : noise.uid) {
        h = detail::fnvByte(h, b);
    }
    return detail::fmix(h);
}

/// The shared session word's magic: a valid previous id sits beside it.
inline constexpr uint32_t kSessionMagic = 0xA5E5F411U;

/// The previous boot's id, or 0 when the magic says the word is garbage.
constexpr uint16_t previousSession(uint32_t magic, uint32_t kept)
{
    return magic == kSessionMagic ? static_cast<uint16_t>(kept) : uint16_t{0};
}

/// This boot's id: never 0, never the previous one.
constexpr uint16_t sessionId(uint16_t previous, const SessionNoise &noise)
{
    return drivelink::aux_common::nextSessionId(previous, mixSessionNoise(noise));
}

} // namespace aux_f411
