#include "fake_imu_bus.hpp"

#include <algorithm>

#include "fake_bus_master.hpp"

namespace fake_imu_bus {

std::array<Device, 2> devices;

void reset()
{
    devices = {};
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
    d.regs[reg + 1] = static_cast<uint8_t>(static_cast<uint16_t>(value) >> 8);
}

} // namespace fake_imu_bus
