#pragma once

#include <array>
#include <math.h> // before the library's own include, which is inside extern "C"

extern "C" {
#include "FusionAhrs.h"
}

namespace imu_fusion {

using Vec3 = std::array<float, 3>;

/// The filter's settings. Changing them keeps the orientation.
struct Settings {
    /// The nominal time between updates, in s: it sets the length of the
    /// start-up ramp and of the rejection timeout. Each update integrates its
    /// own measured time.
    float sample_period_s = 0.01F;
    /// How fast the accel corrects the tilt; 0 leaves it to the gyro alone
    /// once the ramp has ended.
    float gain = 0.5F;
    /// The accel is ignored while it disagrees with the estimated gravity by
    /// more than this, in degrees; 0 never ignores it.
    float accel_rejection_deg = 10.0F;

    bool operator==(const Settings &) const = default;
};

/// The orientation of the sensor in an Earth frame with z up and an arbitrary
/// yaw origin, and what follows from it in the sensor frame.
struct Orientation {
    std::array<float, 4> quaternion{1, 0, 0, 0}; ///< w, x, y, z; unit
    /// Right-handed Z-Y-X angles in rad: yaw -π..π, pitch -π/2..π/2, roll -π..π.
    float yaw = 0, pitch = 0, roll = 0;
    Vec3 gravity{};      ///< m/s², +z when level, as an accelerometer reads at rest
    Vec3 linear_accel{}; ///< m/s², accel - gravity
};

/// 6-axis orientation from a gyro and an accelerometer (x-io Fusion's AHRS,
/// imu_i2c/D-10). Tilt comes from both sensors; yaw is the integrated gyro and
/// drifts. One object per sensor; no allocation, lock or clock.
class OrientationFilter {
public:
    OrientationFilter();

    /// Applies `settings` from the next update. Cheap when nothing changed.
    void configure(const Settings &settings);
    /// Starts from `accel` (m/s²): sets the tilt from it and restarts the 3 s
    /// ramp, whose high gain corrects a tilt taken in motion. The first call
    /// starts at yaw 0. A later one takes the heading that turns the sensor
    /// least from its last orientation: the yaw stays when only roll or only
    /// pitch changed from level, and shifts a little when both did. An accel
    /// near 0 (free fall) keeps the whole orientation.
    void relevel(const Vec3 &accel);
    /// One sample: `gyro` in rad/s, `accel` in m/s², `dt_s` since the previous
    /// sample. `gyro_overrange` says the gyro clipped, so the tilt is wrong by
    /// an unknown angle: the ramp restarts and yaw stays. A `dt_s` that is not
    /// positive and finite changes nothing.
    void update(const Vec3 &gyro, const Vec3 &accel, float dt_s, bool gyro_overrange = false);
    /// The orientation after the last call, with `accel` split into gravity
    /// and linear acceleration.
    Orientation orientation(const Vec3 &accel) const;

private:
    void restartRamp(const FusionQuaternion &orientation);

    Settings m_settings;
    FusionAhrs m_ahrs{};
    bool m_started = false; ///< relevel() has run
};

} // namespace imu_fusion
