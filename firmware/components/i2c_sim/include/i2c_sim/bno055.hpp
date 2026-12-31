#pragma once

// A register-level BNO055 (page 0), grown from the native tests' fake in
// imu_i2c I4. It checks what the driver relies on: the page, the registers
// written only in CONFIG, and the mode-switch times (19 ms into CONFIG, 7 ms
// out of it). SYS_STATUS follows OPR_MODE: 0 in CONFIG, 5 in fusion modes,
// 6 in non-fusion modes.
//
// With a Motion set, it also produces its outputs: the 0x08–0x35 block
// (accel, mag, gyro, Euler, quaternion, linear acceleration, gravity,
// temperature, CALIB_STAT) follows the motion in the units UNIT_SEL selects,
// with only what OPR_MODE produces. CALIB_STAT reads 0 after power-on or a
// reset and 0xFF once the offsets have been written in CONFIG (imu_i2c/D-41). Without
// a Motion, the registers hold what the test wrote.
//
// Errors: `error` (a timeout) from the fault fields, and its own codes for a
// broken rule (kBadTiming, kBadMode, kOutOfRange, kConfigOnly, kWrongPage).
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "i2c_sim/device.hpp"
#include "i2c_sim/motion.hpp"

namespace i2c_sim {

class Bno055 : public Device {
public:
    struct Transfer {
        bool write;
        uint8_t reg;
        size_t length;
        uint64_t at_ms;
    };
    static constexpr core_os::Err kBadTiming = -108;  ///< a transfer before the mode switch settled
    static constexpr core_os::Err kBadMode = -109;    ///< an OPR_MODE write the sensor refuses
    static constexpr core_os::Err kOutOfRange = -110; ///< past the register page
    static constexpr core_os::Err kConfigOnly = -111; ///< a CONFIG-only register outside CONFIG
    static constexpr core_os::Err kWrongPage = -112;  ///< page 1 selected
    static constexpr uint64_t kResetMs = 650;         ///< reset to CONFIG (the driver's figure)

    Bno055() { powerOn(); }

    [[nodiscard]] core_os::Err read(uint8_t reg, std::span<uint8_t> out) override;
    [[nodiscard]] core_os::Err write(uint8_t reg, std::span<const uint8_t> in) override;
    void sleep(uint32_t ms) override { now_ms += ms; }
    void powerOn() override;
    /// Back to CONFIG with CALIB_STAT 0, answering again after kResetMs.
    void spontaneousReset() override;

    /// Uses `clock` (µs, such as a monotonic host clock) as well as the bus
    /// sleeps for the sensor's time.
    void useClock(int64_t (*clock)()) { m_clock = clock; }
    uint64_t nowMs() const;

    std::array<uint8_t, 128> regs{};
    std::array<Transfer, 512> trace{};
    size_t transfers = 0;
    int fail_read_reg = -1, fail_write_reg = -1;
    size_t fail_transfer = 0;          ///< the 1-based transfer that fails with `error`
    core_os::Err error = -107;         ///< a bus timeout, distinguishable from validation
    uint64_t now_ms = 0, ready_at_ms = 0;
    unsigned bad_timing = 0;
    /// When set, the outputs follow it (see above).
    const Motion *motion = nullptr;
    uint32_t noise_id = 0; ///< whose noise this sensor has: another number, other noise

private:
    [[nodiscard]] core_os::Err transfer(bool write, uint8_t reg, size_t length);
    void reset();
    void produce();

    int64_t (*m_clock)() = nullptr;
    bool m_calibrated = false;
};

} // namespace i2c_sim
