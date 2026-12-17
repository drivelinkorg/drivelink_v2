#include "fake_imu_bus.hpp"

#include <algorithm>

#include "fake_bus_master.hpp"

namespace fake_imu_bus {

std::array<Device, 2> devices;

void reset()
{
    devices = {};
    for (auto &device : devices) {
        device.regs[0] = 0xA0;
    }
    fake_bus_master::i2c = {};
    fake_bus_master::i2c.transfer = [](uint8_t address, std::span<const uint8_t> tx, std::span<uint8_t> rx) {
        if (address < 0x28 || address > 0x29) {
            std::ranges::fill(rx, fake_bus_master::kI2cReplyByte);
            return core_os::kOk;
        }
        auto &device = devices[address - 0x28];
        const auto err = rx.empty() ? device.write(tx.front(), tx.subspan(1)) : device.read(tx.front(), rx);
        return err == device.error ? fake_bus_master::kTimeout : err;
    };
    fake_bus_master::i2c.sleep = [](uint32_t ms) {
        for (auto &device : devices) {
            device.delayMs(ms);
        }
    };
}

void put16(Device &d, uint8_t reg, int16_t value)
{
    d.regs[reg] = static_cast<uint8_t>(value);
    d.regs[reg + 1] = static_cast<uint16_t>(value) >> 8;
}

core_os::Err Device::read(uint8_t reg, std::span<uint8_t> out)
{
    const auto err = transfer(false, reg, out.size());
    if (err) { return err; }
    std::copy_n(regs.begin() + reg, out.size(), out.begin());
    return core_os::kOk;
}

core_os::Err Device::write(uint8_t reg, std::span<const uint8_t> in)
{
    const auto err = transfer(true, reg, in.size());
    if (err) { return err; }
    if (reg == 0x3D) {
        if (in[0] > 12 || ((regs[reg] & 15) != 0 && in[0] != 0)) { return -109; }
        ready_at_ms = now_ms + (in[0] == 0 ? 19 : 7);
        if (regs[0x39] != 1) {
            regs[0x39] = in[0] == 0 ? 0 : (in[0] >= 8 ? 5 : 6);
        }
    }
    std::copy(in.begin(), in.end(), regs.begin() + reg);
    return core_os::kOk;
}

core_os::Err Device::transfer(bool write, uint8_t reg, size_t length)
{
    if (transfers < trace.size()) { trace[transfers] = {write, reg, length, now_ms}; }
    ++transfers;
    if (fail_transfer == transfers || (write ? fail_write_reg : fail_read_reg) == reg) { return error; }
    if (now_ms < ready_at_ms) { ++bad_timing; return -108; }
    if (reg + length > regs.size()) { return -110; }
    if (reg != 7 && regs[7] != 0) { return -112; }
    if ((reg == 0x55 || reg == 0x43 || (write && (reg == 0x3B || reg == 0x3E || reg == 0x40 || reg == 0x41 || reg == 0x42))) &&
        (regs[0x3D] & 15) != 0) { return -111; }
    return core_os::kOk;
}

} // namespace fake_imu_bus
