#include "i2c_sim/noise.hpp"

#include <cmath>
#include <numbers>

#include "i2c_sim/motion.hpp"

namespace i2c_sim {
namespace {

constexpr float kTwoPi = 2.F * std::numbers::pi_v<float>;

/// The noise sources of one axis. A sensor has 3 axes with room for 4 sources each.
enum Source : uint32_t { kGyro, kAccel, kOffset, kDriftPhase, kSourcesPerAxis };

/// A number in (0, 1] from the top 32 bits.
float unit(uint64_t bits) { return (static_cast<float>(bits >> 32U) + 1.F) / 4294967296.F; }

/// A sample of the normal distribution with a spread of 1 (Box and Muller's transform).
float normal(uint64_t bits)
{
    return std::sqrt(-2.F * std::log(unit(bits))) * std::cos(kTwoPi * unit(bits << 32U));
}

} // namespace

ImuNoise::Errors ImuNoise::errors(const ImuNoiseFigures &figures, uint32_t sensor, uint64_t sample, float gyro_hz,
                                  float accel_hz) const
{
    Errors out;
    if (scale == 0.F) { return out; }
    // The rms of white noise behind a filter is its density times the square root of the bandwidth.
    const float gyro_rms = figures.gyro_density * std::sqrt(gyro_hz);
    const float accel_rms = figures.accel_density * std::sqrt(accel_hz);
    const float turn = static_cast<float>(sample % kDriftSamples) / static_cast<float>(kDriftSamples);
    for (uint32_t axis = 0; axis < 3; ++axis) {
        const auto bits = [&](Source source, uint64_t n) {
            return noiseBits(seed, (sensor * 3U + axis) * kSourcesPerAxis + source, n);
        };
        const float offset = figures.gyro_offset * (2.F * unit(bits(kOffset, 0)) - 1.F);
        const float drift =
            figures.gyro_offset_per_k * kTemperatureSwingK * std::sin(kTwoPi * (turn + unit(bits(kDriftPhase, 0))));
        const float dps = gyro_rms * normal(bits(kGyro, sample)) + offset + drift;
        out.gyro[axis] = scale * dps * std::numbers::pi_v<float> / 180.F;
        out.accel[axis] = scale * accel_rms * normal(bits(kAccel, sample)) * Motion::kGravity;
    }
    return out;
}

} // namespace i2c_sim
