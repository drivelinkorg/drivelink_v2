#pragma once

// One deterministic motion for the simulated sensors (imu_i2c/D-40): a
// constant yaw rate about +z and gravity on +z. The models read it at their
// own time, and add the errors that `noise` gives their samples (off by default).
#include <array>
#include <cstdint>

#include "i2c_sim/noise.hpp"

namespace i2c_sim {

class Motion {
public:
    static constexpr float kGravity = 9.80665F; ///< m/s²
    static constexpr float kDefaultRate = 0.1F; ///< rad/s

    /// Sets the yaw rate from `now_us` on; the yaw stays continuous.
    void setRate(float rad_s, int64_t now_us);
    float rate() const { return m_rate; }
    /// The yaw at `now_us`, in [0, 2π).
    float yaw(int64_t now_us) const;
    /// The angular rate about the sensor axes, rad/s.
    std::array<float, 3> gyro() const { return {0.F, 0.F, m_rate}; }
    /// The specific force at rest, m/s²: +1 g on z.
    std::array<float, 3> accel() const { return {0.F, 0.F, kGravity}; }

    ImuNoise noise;

private:
    float m_rate = kDefaultRate;
    double m_yaw0 = 0.0;
    int64_t m_t0_us = 0;
};

} // namespace i2c_sim
