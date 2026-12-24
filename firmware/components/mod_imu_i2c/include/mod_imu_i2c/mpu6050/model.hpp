#pragma once

#include "imu_fusion/orientation_filter.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/mpu6050/driver.hpp"

namespace mod_imu_i2c::mpu6050 {

/// The published `available` bits, from the first sample on (imu_i2c/D-45):
/// the fused Euler angles (0), quaternion (1), linear_accel (2) and gravity
/// (3), accel (4), gyro (5), temperature (7) and yaw relative (9).
inline constexpr uint16_t kAvailable = 0x2BF;
/// The readback period (imu_i2c/D-24, imu_i2c/D-34).
inline constexpr int64_t kReadbackUs = 1'000'000;
/// A failed reinit attempt waits this long before the next (imu_i2c/D-34).
inline constexpr int64_t kRetryUs = 1'000'000;
/// Consecutive failed transfers that start a reinit (imu_i2c/D-16, imu_i2c/D-34).
inline constexpr unsigned kFailuresForReinit = 3;
/// The shortest stall time (imu_i2c/D-34).
inline constexpr uint32_t kMinStallUs = 50'000;

/// T_stall = max(50 ms, 3·max(T_sample, T_tick) + 2·T_tick) (imu_i2c/D-34).
uint32_t stallTimeUs(uint32_t sample_us, uint32_t tick_us);

/// The MPU6050 model (imu_i2c I3): 0x68 or 0x69, one 15-byte burst per
/// regular tick with DATA_RDY as the freshness check, a config readback
/// about once a second, and a reinit after a stall, a readback mismatch or
/// three failed transfers, one register transfer per tick (imu_i2c/D-24, imu_i2c/D-34).
/// Each fresh sample updates the orientation filter (imu_i2c/D-10).
class Mpu6050 final : public Model {
public:
    /// Where the tick state machine stands.
    enum class Phase : uint8_t {
        Sampling,   ///< reading the burst, or the readback in its place
        Reset,      ///< reinit: write DEVICE_RESET
        ResetWait,  ///< reinit: 100 ms, then wake with PLL X
        Config,     ///< reinit: the 4-byte config write
        DataReady,  ///< reinit: INT_ENABLE = DATA_RDY_EN (imu_i2c/D-38)
        Readback,   ///< reinit: read back 0x19–0x1C
        Settle,     ///< reinit: 50 ms before samples count again
        RetryWait,  ///< a failed attempt: 1 s, then the next one
    };

    Mpu6050(uint8_t instance, mod_bus::RegisterDevice &device, State &state)
        : m_state(state), m_driver(device), m_instance(instance) {}
    mod_bus::RegisterBudget budget(uint32_t) const override { return {.transfers = 1, .bytes = kSampleBytes}; }
    bool addressValid(uint8_t address) const override { return address == 0x68 || address == 0x69; }
    core_os::Err init(InitFailure &failure) override;
    bool sampling() const override { return true; }
    ReadOutcome readSample(const TickInfo &tick, Sample &out) override;
    uint16_t availability() const override { return kAvailable; }
    core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) override;

    Phase phase() const { return m_phase; }
    /// Whether `Stalled` is raised.
    bool stalled() const { return m_stalled; }

private:
    const Config &config() const { return m_state.mpu6050.config; }
    ReadOutcome sample(const TickInfo &tick, Sample &out);
    ReadOutcome readback(int64_t now_us);
    ReadOutcome reinitStep(const TickInfo &tick, Sample &out);
    ReadOutcome transferFailed(core_os::Err err, int64_t now_us);
    /// Fuses `out`'s offset accel and gyro, with their divisors, into its
    /// orientation fields (imu_i2c/D-49).
    void fuse(const TickInfo &tick, bool gyro_saturated, Sample &out);
    void startReinit(int64_t now_us);
    void failAttempt(int64_t now_us);
    void enterSampling(int64_t now_us);

    State &m_state;
    Driver m_driver;
    uint8_t m_instance;
    Phase m_phase = Phase::Sampling;
    bool m_started = false;           ///< the first sampling tick has set the timestamps
    bool m_read_fresh = false;        ///< the last tick's burst saw DATA_RDY set
    bool m_readback_power = false;    ///< the next readback reads PWR_MGMT_1, not 0x19–0x1C
    bool m_stalled = false;           ///< Stalled is raised
    bool m_fusing = false;            ///< the filter has a sample from this sampling run
    unsigned m_failures = 0;          ///< consecutive failed transfers while sampling
    int64_t m_last_ready_us = 0;      ///< the last tick that saw DATA_RDY set
    int64_t m_last_readback_us = 0;
    int64_t m_step_us = 0;            ///< when the current wait started
    imu_fusion::OrientationFilter m_filter; ///< its heading outlives a reinit (imu_i2c/D-48)
};

} // namespace mod_imu_i2c::mpu6050
