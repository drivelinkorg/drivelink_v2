# IMU fusion

[`OrientationFilter`](include/imu_fusion/orientation_filter.hpp) turns gyro and
accelerometer samples into an orientation, for sensors that don't fuse on
chip. It wraps the AHRS of x-io Fusion
([`vendor/xio_fusion`](../../../vendor/MANIFEST), MIT) in SI units.

- [mod_imu_i2c](../mod_imu_i2c/README.md)'s MPU6050 model uses it.
- It is pure: no IDF, RTOS, logging, clock or allocation, and one object of
  about 140 bytes per sensor.

## Behaviour

- **Frame:** Earth z is up and the yaw origin is where the sensor started.
  The quaternion turns sensor axes into Earth axes; the Euler angles are its
  right-handed Z-Y-X angles (imu_i2c/D-47).
- **Tilt** follows the gyro and is pulled toward the accel by `gain`. A gyro
  bias shifts it by about 2° per °/s at gain 0.5, so remove the bias first.
- **Yaw** is the integrated gyro. Nothing corrects it: it drifts with the
  z bias.
- **Start:** `relevel()` sets the tilt from one accel sample. For the next 3 s
  the gain ramps down from 10, so a tilt taken in motion still converges
  (imu_i2c/D-45).
- **Motion:** the accel is ignored while it points more than
  `accel_rejection_deg` away from the estimated gravity, for at most 5 s.
- **Gaps:** call `relevel()` for the first sample after one; it takes
  the new tilt with the heading that turns the sensor least from its last
  orientation (imu_i2c/D-48). A sensor that didn't move keeps its orientation,
  also when an axis points straight up.
- **Clipped gyro:** pass `gyro_overrange`; the ramp restarts and yaw stays.

`gravity` is +9.81 on z when the sensor lies level, as its accelerometer reads
at rest, and `linear_accel` is the accel minus that.

## Rules

- One task owns a filter.
- The time step of each update is the measured one. `sample_period_s` is only
  the nominal period, which turns the 3 s and 5 s into numbers of updates.
- Updates slower than about 5 Hz overshoot during the ramp, because its first
  gain is 10 per second.
- The library builds with `FUSION_USE_NORMAL_SQRT`: its fast inverse square
  root leaves the quaternion's norm off by 1e-4 (imu_i2c/D-53).

Native tests:
[`test_imu_fusion.cpp`](../../test/native/tests/test_imu_fusion.cpp).
