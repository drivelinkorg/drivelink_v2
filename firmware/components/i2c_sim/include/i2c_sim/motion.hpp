#pragma once

// One deterministic motion for the simulated sensors (imu_i2c/D-40): a
// constant yaw rate about +z, gravity on +z, no noise. The models read it
// at their own time.
#include <array>
#include <cstdint>

namespace i2c_sim {

class Motion {
public:
    static constexpr float kGravity = 9.80665F; ///< m/s²
    static constexpr float kDefaultRate = 0.1F; ///< rad/s, as imu.mock turned

    /// Sets the yaw rate from `now_us` on; the yaw stays continuous.
    void setRate(float rad_s, int64_t now_us);
    float rate() const { return m_rate; }
    /// The yaw at `now_us`, in [0, 2π).
    float yaw(int64_t now_us) const;
    /// The angular rate about the sensor axes, rad/s.
    std::array<float, 3> gyro() const { return {0.F, 0.F, m_rate}; }
    /// The specific force at rest, m/s²: +1 g on z.
    std::array<float, 3> accel() const { return {0.F, 0.F, kGravity}; }

private:
    float m_rate = kDefaultRate;
    double m_yaw0 = 0.0;
    int64_t m_t0_us = 0;
};

} // namespace i2c_sim
