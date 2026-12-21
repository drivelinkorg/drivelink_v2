#include "fake_mpu6050.hpp"

namespace fake_mpu6050 {

std::array<Device, 2> devices;

void install()
{
    for (auto &device : devices) {
        device = Device{};
        device.powerOn();
    }
    fake_bus_master::i2c = {};
    fake_bus_master::i2c.transfer = [](uint8_t address, std::span<const uint8_t> tx, std::span<uint8_t> rx) {
        if (address != 0x68 && address != 0x69) {
            return fake_bus_master::kAborted;
        }
        auto &device = devices[address - 0x68];
        return rx.empty() ? device.write(tx.front(), tx.subspan(1)) : device.read(tx.front(), rx);
    };
    fake_bus_master::i2c.sleep = [](uint32_t ms) {
        for (auto &device : devices) {
            device.sleep(ms);
        }
    };
}

} // namespace fake_mpu6050
