#pragma once

// vdev's simulated I2C sensors (imu_i2c/D-40, imu_i2c/D-42): every I2C unit of
// the board hosts a BNO055 at 0x28 and 0x29 and an MPU6050 at 0x68 and 0x69 from the
// i2c_sim library, on one motion. They power on when vdev starts and keep
// their state across REBOOT. The functions below are the scenario hooks;
// each returns false for a unit or address it doesn't know.
#include <cstdint>

namespace vdev::i2c {

/// `imu-motion RATE`: the yaw rate of every simulated IMU, rad/s.
bool setMotionRate(float rad_s);
/// `imu-noise SCALE [SEED]`: the noise and gyro offset of every simulated IMU, 0 (off) to 10 times the
/// datasheets' figures.
bool setNoise(float scale, uint16_t seed);
/// `i2c-fail UNIT ADDR nack|timeout N`: the next N transfers fail.
bool fail(unsigned unit, unsigned address, bool timeout, unsigned count);
enum class Sensor {
    Unplug, ///< `i2c-unplug UNIT ADDR`: every transfer NACKs
    Replug, ///< `i2c-replug UNIT ADDR`: plugged in, powered on again
    Reset,  ///< `imu-reset UNIT ADDR`: a spontaneous sensor reset
};
bool sensor(Sensor hook, unsigned unit, unsigned address);
/// `i2c-hold UNIT on|off`: SDA held low until the lines are cleared.
bool hold(unsigned unit, bool on);

} // namespace vdev::i2c
