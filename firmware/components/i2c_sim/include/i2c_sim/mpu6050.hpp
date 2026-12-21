#pragma once

// A register-level MPU6050 (imu_i2c I3, moved here in I4): the registers the
// driver uses, a reset back to sleep, auto-increment, and DATA_RDY at the
// configured output rate, which reading INT_STATUS clears (RM rev 4.0
// §4.17, imu_i2c/D-38). Its samples come from the raw values below, or from a
// Motion when one is set. Fault hooks: failed transfers, a wrong WHO_AM_I,
// a spontaneous reset, a stalled DATA_RDY, a register that changes on its
// own, a stuck register, and unplugging. Errors are kNack and kTimeout.
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <span>

#include "i2c_sim/device.hpp"
#include "i2c_sim/motion.hpp"

namespace i2c_sim {

class Mpu6050 : public Device {
public:
    struct Transfer {
        bool write;
        uint8_t reg;
        size_t length;
        int64_t at_us;
    };

    /// Power-on: every register at its reset value, asleep, attached.
    void powerOn() override;

    // Time. The sensor's time is the clock (simulated by default, or a
    // real one) plus every bus sleep.
    /// Sets the simulated time; DATA_RDY and the outputs catch up to it.
    void setTime(int64_t now_us);
    void advance(int64_t us) { setTime(m_sim_us + us); }
    int64_t now() const;
    /// Uses `clock` (such as core_os::nowUs) in place of the simulated time.
    void useClock(int64_t (*clock)()) { m_clock = clock; }
    void sleep(uint32_t ms) override { m_slept_us += static_cast<int64_t>(ms) * 1000; }

    // The bus side: a register write (register byte, then data) or a
    // register-select read.
    core_os::Err write(uint8_t reg, std::span<const uint8_t> data) override;
    core_os::Err read(uint8_t reg, std::span<uint8_t> out) override;

    // Fault hooks.
    /// The next `count` transfers fail with `err` (kNack or kTimeout).
    void failNext(unsigned count, core_os::Err err);
    /// The WHO_AM_I value after the next reset or power-on.
    uint8_t who_am_i = 0x68;
    /// Registers back to their reset values, asleep, as after a brown-out.
    void spontaneousReset() override;
    /// While true, no new sample arrives and DATA_RDY stays clear.
    bool stall_data_ready = false;
    /// The sensor changes `reg` to `value` on its own.
    void corrupt(uint8_t reg, uint8_t value) { m_regs[reg] = value; }
    /// `reg` reads back `value` whatever is written to it (-1: none).
    void stick(int reg, uint8_t value)
    {
        m_stuck_reg = reg;
        m_stuck_value = value;
    }
    /// Unplugged: every transfer NACKs. Replugging powers the sensor on again.
    void unplug() { m_attached = false; }
    void replug();

    // The measurement the next samples carry, as raw register values, used
    // while no motion is set.
    std::array<int16_t, 3> accel{0, 0, 8192}; ///< +1 g on z at ±4 g
    std::array<int16_t, 3> gyro{};
    int16_t temperature = -521; ///< 35 °C
    /// When set, the samples follow it at the configured ranges, at 25 °C.
    const Motion *motion = nullptr;

    // Observation.
    uint8_t reg(uint8_t r) const { return m_regs[r]; }
    bool asleep() const { return (m_regs[kPwrMgmt1] & 0x40) != 0; }
    size_t transfers() const { return m_transfers; }
    const Transfer &transfer(size_t i) const { return m_trace[i % m_trace.size()]; }
    size_t trace_capacity() const { return m_trace.size(); }
    unsigned samples() const { return m_samples; }    ///< samples generated
    unsigned early() const { return m_early; }        ///< transfers within 100 ms of a DEVICE_RESET write
    unsigned resets() const { return m_resets; }      ///< DEVICE_RESET writes
    uint32_t samplePeriodUs() const;

    static constexpr uint8_t kPwrMgmt1 = 0x6B;

private:
    core_os::Err transfer(bool write, uint8_t reg, size_t length);
    void catchUp();
    void reset();
    void latchSample();
    void motionSample(std::array<int16_t, 3> &a, std::array<int16_t, 3> &g, int16_t &t) const;
    bool measuring() const;
    void restartSampling();

    std::array<uint8_t, 128> m_regs{};
    std::array<Transfer, 4096> m_trace{};
    size_t m_transfers = 0;
    unsigned m_fail_count = 0, m_samples = 0, m_early = 0, m_resets = 0;
    core_os::Err m_fail_err = 0;
    int m_stuck_reg = -1;
    uint8_t m_stuck_value = 0;
    bool m_attached = true;
    int64_t m_sim_us = 0, m_slept_us = 0, m_reset_at_us = INT64_MIN / 2, m_next_sample_us = 0;
    int64_t (*m_clock)() = nullptr;
};

} // namespace i2c_sim
