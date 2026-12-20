#pragma once
#include "mod_bus/i2c_register_client.hpp"

namespace mod_imu_bno055 {
// The blocking register interface the driver uses, now shared in mod_bus.
// I2 removes this alias (imu_i2c D-26); it keeps the IMU test files unchanged in I1.
using Bus = mod_bus::RegisterDevice;
} // namespace mod_imu_bno055
