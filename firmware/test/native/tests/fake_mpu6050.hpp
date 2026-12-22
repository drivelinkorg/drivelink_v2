#pragma once

// The MPU6050 register model of i2c_sim (imu_i2c/D-39) as the MPU6050 tests
// use it: two sensors at 0x68 and 0x69 behind the native fake bus master
// (`fake_bus_master::i2c.transfer`); any other address NACKs.
#include <array>

#include "fake_bus_master.hpp"
#include "i2c_sim/mpu6050.hpp"

namespace fake_mpu6050 {

static_assert(i2c_sim::kNack == fake_bus_master::kAborted && i2c_sim::kTimeout == fake_bus_master::kTimeout);

using Device = i2c_sim::Mpu6050;
using Transfer = i2c_sim::Mpu6050::Transfer;

/// The sensors at 0x68 and 0x69.
extern std::array<Device, 2> devices;
/// Powers both on and routes the fake bus master to them: 0x68 and 0x69 reach
/// a device, any other address NACKs; bus sleeps advance both devices' time.
void install();

} // namespace fake_mpu6050
