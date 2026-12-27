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
/// Ticks with a failed transfer, no sample between them, that start a reinit
/// (imu_i2c/D-16, imu_i2c/D-34), and ticks in a row whose FIFO doesn't hold whole frames.
inline constexpr unsigned kFailuresForReinit = 3;
/// The shortest stall time (imu_i2c/D-34).
inline constexpr uint32_t kMinStallUs = 50'000;

/// T_stall = max(50 ms, 3·max(T_sample, T_tick) + 2·T_tick) (imu_i2c/D-34).
uint32_t stallTimeUs(uint32_t sample_us, uint32_t tick_us);

// calibrate_gyro_bias (imu_i2c/D-61): the samples averaged, those dropped first
// while the new rate settles, and the rate, whatever the configured one.
inline constexpr size_t kBiasSamples = 160, kBiasDropped = 10;
inline constexpr uint32_t kBiasHz = 200;
/// Its wait between FIFO reads: at least 4 samples.
inline constexpr uint32_t kBiasPollMs = 20;
/// What a sensor at rest stays within: the spread (one sigma) of every gyro and
/// accel axis, and the mean of every gyro axis. The noise is below 0.1 °/s and
/// 0.07 m/s² at the widest filter, and the zero-rate output within ±20 °/s
/// (PS rev 3.4 §6.1, §6.2).
inline constexpr float kRestGyroSigmaDps = 0.5F, kRestAccelSigma = 0.2F, kRestGyroMeanDps = 30.0F;

/// The MPU6050 model (imu_i2c I3, I7): 0x68 or 0x69. Every tick reads all the
/// samples in the sensor's FIFO, fuses each with its own time step and hands
/// out the newest (imu_i2c/D-59, imu_i2c/D-60). About once a second it reads part of the
/// configuration back. A stall, a readback mismatch, three failed ticks or a
/// FIFO that stays misaligned reinitialize the sensor, one step per tick
/// (imu_i2c/D-34).
class Mpu6050 final : public Model {
public:
    /// Where the tick state machine stands.
    enum class Phase : uint8_t {
        Sampling,   ///< reading the FIFO
        Reset,      ///< reinit: write DEVICE_RESET
        ResetWait,  ///< reinit: 100 ms, then wake with PLL X
        Config,     ///< reinit: the 4-byte config write
        FifoSources, ///< reinit: what enters the FIFO
        Readback,   ///< reinit: read back 0x19–0x1C
        Settle,     ///< reinit: 50 ms before samples count again
        RetryWait,  ///< a failed attempt: 1 s, then the next one
    };

    Mpu6050(uint8_t instance, mod_bus::RegisterDevice &device, State &state)
        : m_state(state), m_driver(device), m_instance(instance) {}
    /// The samples of one period and one more, the count, and the readback.
    mod_bus::RegisterBudget budget(uint32_t period_us) const override;
    bool addressValid(uint8_t address) const override { return address == 0x68 || address == 0x69; }
    [[nodiscard]] core_os::Err init(InitFailure &failure) override;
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
    /// The periodic readback, one half of the configuration at a time.
    [[nodiscard]] core_os::Err readback();
    ReadOutcome reinitStep(const TickInfo &tick, Sample &out);
    ReadOutcome transferFailed(core_os::Err err, int64_t now_us);
    /// Reads `frames` whole frames, fuses each and leaves the newest in `out`.
    ReadOutcome readFrames(const TickInfo &tick, size_t frames, Sample &out);
    /// Fuses one sample's offset accel and gyro, with their divisors (imu_i2c/D-49),
    /// measured at `at_us`. After a gap longer than `gap_us` it takes the tilt
    /// again, because the rotation meanwhile is unknown (imu_i2c/D-48).
    void fuse(int64_t at_us, int64_t gap_us, bool gyro_saturated, const Sample &sample);
    /// Fills `out`'s orientation fields from the filter.
    void orient(Sample &out) const;
    int64_t stallUs(const TickInfo &tick) const;
    core::Status calibrateGyroBias(core::ActionOut &out);
    void startReinit(int64_t now_us);
    void failAttempt(int64_t now_us);
    void enterSampling(int64_t now_us);

    State &m_state;
    Driver m_driver;
    uint8_t m_instance;
    Phase m_phase = Phase::Sampling;
    bool m_started = false;           ///< the first sampling tick has set the timestamps
    bool m_restart_fifo = true;       ///< the FIFO's content or boundaries are unknown
    bool m_synced = false;            ///< the next frame follows the sample at m_newest_us
    bool m_readback_running = false;  ///< the next readback reads USER_CTRL and PWR_MGMT_1, not 0x19–0x1C
    bool m_stalled = false;           ///< Stalled is raised
    bool m_fusing = false;            ///< the filter has a sample from this sampling run
    unsigned m_failures = 0;          ///< ticks with a failed transfer since the last sample
    unsigned m_misaligned = 0;        ///< ticks in a row without whole frames
    int64_t m_newest_us = 0;          ///< when the last fused sample was measured
    int64_t m_counted_us = 0;         ///< the last count: every later sample is newer
    int64_t m_last_frame_us = 0;      ///< the last tick that found a frame, for the stall
    int64_t m_last_readback_us = 0;
    int64_t m_step_us = 0;            ///< when the current wait started
    imu_fusion::OrientationFilter m_filter; ///< its heading outlives a reinit (imu_i2c/D-48)
};

} // namespace mod_imu_i2c::mpu6050
