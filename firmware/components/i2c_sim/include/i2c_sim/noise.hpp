#pragma once

#include <array>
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

/// What the datasheet of a sensor gives for its noise and gyro offset.
struct ImuNoiseFigures {
    float gyro_density;      ///< (°/s)/√Hz
    float accel_density;     ///< g/√Hz
    float gyro_offset;       ///< °/s, the largest either way
    float gyro_offset_per_k; ///< °/s for each kelvin
};

/// How far the errors of the sensors' samples go (simulation/D-65): `imu-noise SCALE [SEED]`.
struct ImuNoise {
    static constexpr float kMaxScale = 10.F;
    /// How much the sensor's temperature swings, and in how many samples. No datasheet says that: an assumption for a
    /// sensor at rest in a room. The offset follows it slowly enough to stay still through a bias calibration.
    static constexpr float kTemperatureSwingK = 1.F;
    static constexpr uint64_t kDriftSamples = 600'000;

    float scale = 0.F; ///< 0 is off, 1 the datasheet's figures
    uint32_t seed = 1;

    /// The error of one sample: what to add to the gyro (rad/s) and to the accelerometer (m/s²).
    struct Errors {
        std::array<float, 3> gyro{};
        std::array<float, 3> accel{};
    };
    /// For sample number `sample` of sensor `sensor`, whose filters pass `gyro_hz` and `accel_hz`. The errors depend on
    /// nothing else.
    Errors errors(const ImuNoiseFigures &figures, uint32_t sensor, uint64_t sample, float gyro_hz, float accel_hz) const;
};

} // namespace i2c_sim
