#pragma once
#include "mod_bus/i2c_register_client.hpp"
#include "mod_imu_i2c/bno055/state.hpp"

namespace mod_imu_i2c::bno055 {
inline constexpr size_t kSampleBytes = 54;

// Pure, instance-owned BNO055 register logic. No driver-global context.
class Driver {
public:
    explicit Driver(mod_bus::RegisterDevice &bus) : m_bus(bus) {}
    [[nodiscard]] core_os::Err init();
    [[nodiscard]] core_os::Err setMode(uint8_t mode);
    [[nodiscard]] core_os::Err readSample(Sample &out);
    [[nodiscard]] core_os::Err readCalibration(Calibration &out);
    [[nodiscard]] core_os::Err applyCalibration(const Calibration &cal);
    uint8_t mode() const { return m_mode; }
private:
    [[nodiscard]] core_os::Err writeByte(uint8_t reg, uint8_t value);
    [[nodiscard]] core_os::Err calibration(Calibration &cal, bool write);
    [[nodiscard]] core_os::Err waitMode(uint8_t expected);
    mod_bus::RegisterDevice &m_bus;
    uint8_t m_mode = 255;
};
} // namespace mod_imu_i2c::bno055
