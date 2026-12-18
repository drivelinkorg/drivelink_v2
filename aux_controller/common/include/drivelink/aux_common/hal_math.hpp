#pragma once

/// Pure conversions from aux_common's HAL values to the motor and servo
/// hardware seams' (`mod_motor::hw::PwmDirOutput`, `mod_servo::hw::ServoOutput`)
/// that every aux target's Hal drives.

#include <cstdint>

#include "drivelink/protocol/aux_link/cyclic.hpp"

namespace drivelink::aux_common {

/// The largest duty value of a servo backend with `resolution_bits` of duty
/// resolution (14 on the S3's LEDC, 16 on STM32 timers).
constexpr uint32_t servoMaxDutyTicks(uint32_t resolution_bits)
{
    return resolution_bits >= 32U ? 0xFFFFFFFFU : (uint32_t{1} << resolution_bits) - 1U;
}

/// A pulse of `pulse_us` at `freq_hz` in duty ticks of a `resolution_bits`
/// backend, rounded, at most servoMaxDutyTicks() (a pulse as long as the
/// period or longer).
constexpr uint32_t servoDutyTicks(uint16_t pulse_us, uint16_t freq_hz, uint32_t resolution_bits)
{
    const uint32_t max_ticks = servoMaxDutyTicks(resolution_bits);
    // pulse_us * freq_hz < 2^32, so the product with 2^32 still fits in 64 bits.
    const uint32_t bits = resolution_bits > 32U ? 32U : resolution_bits;
    const uint64_t scaled = static_cast<uint64_t>(pulse_us) * freq_hz * (uint64_t{1} << bits);
    const uint64_t ticks = (scaled + 500000U) / 1000000U;
    return ticks > max_ticks ? max_ticks : static_cast<uint32_t>(ticks);
}

/// aux_common's motor magnitude (0..kDutyFullScale) and DIR level as the
/// motor seam's signed duty in [-1, 1]: negative drives DIR high.
constexpr float motorDuty(uint16_t magnitude, bool reverse)
{
    constexpr auto kFull = static_cast<uint16_t>(drivelink::protocol::aux_link::kDutyFullScale);
    const float m = static_cast<float>(magnitude > kFull ? kFull : magnitude) / static_cast<float>(kFull);
    return reverse ? -m : m;
}

} // namespace drivelink::aux_common
