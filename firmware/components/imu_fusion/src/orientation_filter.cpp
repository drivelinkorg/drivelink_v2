#include "imu_fusion/orientation_filter.hpp"

#include <cmath>
#include <numbers>

namespace imu_fusion {
namespace {
constexpr float kGravity = 9.80665F; // m/s²
constexpr float kRadToDeg = 180.0F / std::numbers::pi_v<float>;
// The accel is ignored for at most this long before the filter trusts it again.
constexpr float kRejectionTimeoutS = 5.0F;
// Below this (m/s²) an accel has no usable direction.
constexpr float kMinAccel = 0.05F;

FusionVector toFusion(const Vec3 &v, float scale)
{
    FusionVector out;
    for (size_t i = 0; i < v.size(); ++i) {
        out.array[i] = v[i] * scale;
    }
    return out;
}

float norm(const Vec3 &v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

/// The heading that turns `tilt` about Earth z to the orientation nearest to
/// `previous`. The Euler yaw can't serve here: near pitch ±90° only its
/// combination with roll is defined, so keeping it alone would turn the sensor.
float nearestHeading(const FusionQuaternion &previous, const FusionQuaternion &tilt)
{
    const auto &p = previous.element;
    const auto &t = tilt.element;
    // w and z of previous * conjugate(tilt): its turn about Earth z.
    const float w = p.w * t.w + p.x * t.x + p.y * t.y + p.z * t.z;
    const float z = p.z * t.w - p.w * t.z + p.y * t.x - p.x * t.y;
    return 2.0F * std::atan2(z, w);
}

FusionQuaternion aboutAxis(size_t axis, float angle)
{
    FusionQuaternion q{};
    q.array[0] = std::cos(0.5F * angle);
    q.array[axis + 1] = std::sin(0.5F * angle);
    return q;
}
} // namespace

OrientationFilter::OrientationFilter()
{
    FusionAhrsInitialise(&m_ahrs);
    m_settings.sample_period_s = 0.0F; // differs from every valid setting
    configure(Settings{});
}

void OrientationFilter::configure(const Settings &settings)
{
    if (settings == m_settings) {
        return;
    }
    m_settings = settings;
    const FusionAhrsSettings library{
        .sampleRate = 1.0F / settings.sample_period_s,
        .convention = FusionConventionNwu,
        .gain = settings.gain,
        .gyroscopeRange = 0.0F, // the caller knows when the raw gyro clipped
        .accelerationRejection = settings.accel_rejection_deg,
        .magneticRejection = 0.0F,
        .rejectionTimeout = kRejectionTimeoutS,
    };
    FusionAhrsSetSettings(&m_ahrs, &library);
}

void OrientationFilter::restartRamp(const FusionQuaternion &orientation)
{
    FusionAhrsRestart(&m_ahrs);
    FusionAhrsSetQuaternion(&m_ahrs, orientation);
}

void OrientationFilter::relevel(const Vec3 &accel)
{
    const FusionQuaternion previous = FusionAhrsGetQuaternion(&m_ahrs);
    const bool first = !m_started;
    m_started = true;
    if (norm(accel) < kMinAccel) {
        restartRamp(previous);
        return;
    }
    const float roll = std::atan2(accel[1], accel[2]);
    const float pitch = std::atan2(-accel[0], std::hypot(accel[1], accel[2]));
    const FusionQuaternion tilt = FusionQuaternionProduct(aboutAxis(1, pitch), aboutAxis(0, roll));
    const float heading = first ? 0.0F : nearestHeading(previous, tilt);
    restartRamp(FusionQuaternionProduct(aboutAxis(2, heading), tilt));
}

void OrientationFilter::update(const Vec3 &gyro, const Vec3 &accel, float dt_s, bool gyro_overrange)
{
    if (!std::isfinite(dt_s) || dt_s <= 0.0F) {
        return;
    }
    if (gyro_overrange) {
        restartRamp(FusionAhrsGetQuaternion(&m_ahrs));
    }
    FusionAhrsSetSamplePeriod(&m_ahrs, dt_s);
    const FusionVector none{};
    // Not FusionAhrsUpdateNoMagnetometer: that one holds the heading at 0
    // through the ramp (imu_i2c/D-45). A zero vector is "no measurement" for
    // both the magnetometer and an accel without a direction.
    FusionAhrsUpdate(&m_ahrs, toFusion(gyro, kRadToDeg),
                     norm(accel) < kMinAccel ? none : toFusion(accel, 1.0F / kGravity), none);
}

Orientation OrientationFilter::orientation(const Vec3 &accel) const
{
    Orientation out;
    const FusionQuaternion q = FusionAhrsGetQuaternion(&m_ahrs);
    const FusionEuler euler = FusionQuaternionToEuler(q);
    const FusionVector gravity = FusionAhrsGetGravity(&m_ahrs);
    for (size_t i = 0; i < out.quaternion.size(); ++i) {
        out.quaternion[i] = q.array[i];
    }
    out.yaw = euler.angle.yaw / kRadToDeg;
    out.pitch = euler.angle.pitch / kRadToDeg;
    out.roll = euler.angle.roll / kRadToDeg;
    for (size_t i = 0; i < out.gravity.size(); ++i) {
        out.gravity[i] = gravity.array[i] * kGravity;
        out.linear_accel[i] = accel[i] - out.gravity[i];
    }
    return out;
}

} // namespace imu_fusion
