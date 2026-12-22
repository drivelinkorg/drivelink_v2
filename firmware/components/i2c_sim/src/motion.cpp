#include "i2c_sim/motion.hpp"

#include <cmath>
#include <numbers>

namespace i2c_sim {

namespace {
constexpr double kTwoPi = 2.0 * std::numbers::pi;

double wrap(double angle)
{
    const double out = std::fmod(angle, kTwoPi);
    return out < 0.0 ? out + kTwoPi : out;
}
} // namespace

void Motion::setRate(float rad_s, int64_t now_us)
{
    m_yaw0 = wrap(m_yaw0 + static_cast<double>(m_rate) * static_cast<double>(now_us - m_t0_us) * 1e-6);
    m_t0_us = now_us;
    m_rate = rad_s;
}

float Motion::yaw(int64_t now_us) const
{
    const auto out = static_cast<float>(
        wrap(m_yaw0 + static_cast<double>(m_rate) * static_cast<double>(now_us - m_t0_us) * 1e-6));
    return out >= static_cast<float>(kTwoPi) ? 0.F : out;
}

} // namespace i2c_sim
