#pragma once

// A register-level MPU6050 (imu_i2c I3, moved here in I4): the registers the
// driver uses, a reset back to sleep, auto-increment, and DATA_RDY at the
// configured output rate, which reading INT_STATUS clears (RM rev 4.0
// §4.17), and the 1024-byte FIFO (§4.7, §4.29, §4.32, §4.33, imu_i2c/D-59). Its
// samples come from the raw values below, or from a Motion when one is set.
// Fault hooks: failed transfers, a wrong WHO_AM_I, a spontaneous reset, a
// stalled sampling, a register that changes on its own, a stuck register, a
// FIFO read that fails part way, stray FIFO bytes, a clock that is off, and
// unplugging. Errors are kNack and kTimeout.
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <functional>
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
    [[nodiscard]] core_os::Err write(uint8_t reg, std::span<const uint8_t> data) override;
    [[nodiscard]] core_os::Err read(uint8_t reg, std::span<uint8_t> out) override;

    // Fault hooks.
    /// The next `count` transfers fail with `err` (kNack or kTimeout).
    void failNext(unsigned count, core_os::Err err);
    /// The WHO_AM_I value after the next reset or power-on.
    uint8_t who_am_i = 0x68;
    /// Registers back to their reset values, asleep, as after a brown-out.
    void spontaneousReset() override;
    /// While true, no new sample arrives: DATA_RDY stays clear and the FIFO doesn't fill.
    bool stall_data_ready = false;
    /// The sensor changes `reg` to `value` on its own.
    void corrupt(uint8_t reg, uint8_t value) { m_regs[reg] = value; }
    /// `reg` reads back `value` whatever is written to it (-1: none).
    void stick(int reg, uint8_t value)
    {
        m_stuck_reg = reg;
        m_stuck_value = value;
    }
    /// The next read of FIFO_R_W takes `bytes` out of the FIFO, then fails with `err`.
    void failFifoRead(size_t bytes, core_os::Err err)
    {
        m_fifo_fail_bytes = bytes;
        m_fifo_fail_err = err;
    }
    /// `count` bytes that belong to no sample enter the FIFO.
    void strayFifoBytes(size_t count);
    /// Added to every sample period: the sensor's clock runs slow (> 0) or fast (< 0).
    int32_t period_error_us = 0;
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
    uint32_t noise_id = 0; ///< whose noise this sensor has: another number, other noise
    /// When set, called before each sample with its time, to change the raw values above.
    std::function<void(int64_t at_us)> before_sample;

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

    size_t fifoCount() const { return m_fifo_count; } ///< bytes in the FIFO now

    static constexpr uint8_t kPwrMgmt1 = 0x6B;
    static constexpr size_t kFifoBytes = 1024;

private:
    [[nodiscard]] core_os::Err transfer(bool write, uint8_t reg, size_t length);
    void catchUp();
    void reset();
    void latchSample();
    void fillFifo();
    void pushFifo(uint8_t byte);
    uint8_t popFifo();
    uint8_t readRegister(uint8_t r);
    void writeUserCtrl(uint8_t value);
    int64_t actualPeriodUs() const;
    void motionSample(std::array<int16_t, 3> &a, std::array<int16_t, 3> &g, int16_t &t) const;
    bool measuring() const;
    void restartSampling();

    std::array<uint8_t, 128> m_regs{};
    std::array<uint8_t, kFifoBytes> m_fifo{}; ///< a ring from m_fifo_head
    size_t m_fifo_head = 0, m_fifo_count = 0, m_fifo_fail_bytes = 0;
    uint8_t m_fifo_last = 0;        ///< an empty FIFO reads its last byte again
    uint8_t m_count_low = 0;        ///< latched by the read of FIFO_COUNT_H
    core_os::Err m_fifo_fail_err = 0;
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
