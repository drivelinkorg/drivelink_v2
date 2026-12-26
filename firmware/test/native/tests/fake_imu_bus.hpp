#pragma once
// The BNO055 register model of i2c_sim (imu_i2c/D-39) as the BNO055 tests
// use it: a mod_bus::RegisterDevice for the driver tests, and two sensors at
// 0x28 and 0x29 behind the native fake bus master for the module tests.
#include "i2c_sim/bno055.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include <array>
namespace fake_imu_bus {
using Transfer = i2c_sim::Bno055::Transfer;
struct Device final : i2c_sim::Bno055, mod_bus::RegisterDevice {
    [[nodiscard]] core_os::Err read(uint8_t reg, std::span<uint8_t> out) override { return Bno055::read(reg, out); }
    [[nodiscard]] core_os::Err write(uint8_t reg, std::span<const uint8_t> in) override { return Bno055::write(reg, in); }
    void delayMs(uint32_t ms) override { sleep(ms); }
};
extern std::array<Device,2> devices;
void reset();
void put16(Device &d, uint8_t reg, int16_t value);
}
