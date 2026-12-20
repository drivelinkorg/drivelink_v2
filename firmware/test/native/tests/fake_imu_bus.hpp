#pragma once
#include "mod_bus/i2c_register_client.hpp"
#include <array>
namespace fake_imu_bus {
struct Transfer { bool write; uint8_t reg; size_t length; uint64_t at_ms; };
struct Device final : mod_bus::RegisterDevice {
    std::array<uint8_t,128> regs{};
    std::array<Transfer,512> trace{};
    size_t transfers = 0;
    int fail_read_reg = -1, fail_write_reg = -1;
    size_t fail_transfer = 0;
    core_os::Err error = -107; // a bus timeout, distinguishable from validation
    uint64_t now_ms = 0, ready_at_ms = 0;
    unsigned bad_timing = 0;

    core_os::Err read(uint8_t reg, std::span<uint8_t> out) override;
    core_os::Err write(uint8_t reg, std::span<const uint8_t> in) override;
    void delayMs(uint32_t ms) override { now_ms += ms; }

private:
    core_os::Err transfer(bool write, uint8_t reg, size_t length);
};
extern std::array<Device,2> devices;
void reset();
void put16(Device &d, uint8_t reg, int16_t value);
}
