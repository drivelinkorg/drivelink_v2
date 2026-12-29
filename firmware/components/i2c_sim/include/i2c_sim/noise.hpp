#pragma once

#include <cstdint>

namespace i2c_sim {

/// 64 random bits for one sample of one noise source. They depend on the arguments alone, so a run with the
/// same seed gives the same noise whatever the pace or the order in which its samples are taken.
/// (SplitMix64: Steele, Lea and Flood, "Fast splittable pseudorandom number generators", 2014.)
constexpr uint64_t noiseBits(uint32_t seed, uint32_t source, uint64_t sample) noexcept
{
    const auto mix = [](uint64_t x) {
        x += 0x9E37'79B9'7F4A'7C15U;
        x = (x ^ (x >> 30U)) * 0xBF58'476D'1CE4'E5B9U;
        x = (x ^ (x >> 27U)) * 0x94D0'49BB'1331'11EBU;
        return x ^ (x >> 31U);
    };
    return mix(mix(uint64_t{seed} << 32U | source) ^ sample);
}

} // namespace i2c_sim
