#pragma once

// An address-keyed simulated I2C bus with fault hooks (imu_i2c/D-39, imu_i2c/D-42).
// A host routes its master's transfers here; the bus finds the device by
// its 7-bit address, applies the hooks and returns kOk, kNack or kTimeout.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "i2c_sim/device.hpp"

namespace i2c_sim {

class Bus {
public:
    static constexpr size_t kMaxDevices = 8;
    static constexpr unsigned kMaxFailures = 1000;

    /// Adds `device` at `address` (0x08–0x77); false when full, taken or out
    /// of range. The bus doesn't own it.
    bool attach(uint8_t address, Device &device);
    Device *find(uint8_t address);

    /// A register write (`tx` is the register byte and its data, `rx` empty)
    /// or a register-select read (`tx` the register byte). An address
    /// without a plugged device NACKs; a device's own error other than a
    /// timeout reaches the master as a NACK.
    [[nodiscard]] core_os::Err transfer(uint8_t address, std::span<const uint8_t> tx, std::span<uint8_t> rx);
    /// Forwards a bus sleep to every device (for simulated clocks).
    void sleep(uint32_t ms);

    // Fault hooks, keyed by address. False for an address with no device.
    /// The next `count` transfers to `address` fail with `err` (kNack or
    /// kTimeout); `count` is capped at kMaxFailures.
    bool failNext(uint8_t address, unsigned count, core_os::Err err);
    /// Every transfer to `address` NACKs until it is replugged.
    bool unplug(uint8_t address);
    /// Plugs the device back in; it powers on again.
    bool replug(uint8_t address);
    /// A reset of the device that the master didn't ask for.
    bool reset(uint8_t address);
    /// A device holding SDA low: while held, every transfer times out and
    /// the master reads SDA low. Clearing the lines (nine clocks) frees it.
    void hold(bool held) { m_held = held; }
    bool held() const { return m_held; }
    void clearLines() { m_held = false; }

private:
    struct Slot {
        Device *device = nullptr;
        uint8_t address = 0;
        bool plugged = true;
        unsigned failures = 0;
        core_os::Err failure = kNack;
    };
    Slot *slot(uint8_t address);

    std::array<Slot, kMaxDevices> m_slots{};
    size_t m_count = 0;
    bool m_held = false;
};

} // namespace i2c_sim
