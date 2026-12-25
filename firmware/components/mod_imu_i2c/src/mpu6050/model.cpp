#include "mod_imu_i2c/mpu6050/model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>

#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include "mod_imu_i2c/bno055/state.hpp"

namespace mod_imu_i2c::mpu6050 {
namespace {
namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;
namespace d = drivelink::protocol::defs::imu_i2c;
constexpr int64_t kResetWaitUs = static_cast<int64_t>(kResetWaitMs) * 1000;
constexpr int64_t kSettleUs = static_cast<int64_t>(kSettleMs) * 1000;

/// Reads `frames` whole frames out of the FIFO, oldest first, and calls `on_frame` with each.
template <typename OnFrame>
core_os::Err forEachFrame(Driver &driver, size_t frames, OnFrame &&on_frame)
{
    std::array<uint8_t, kFramesPerRead * kFrameBytes> buffer{};
    while (frames != 0U) {
        const size_t count = std::min(frames, kFramesPerRead);
        if (const auto err = driver.readFrames({buffer.data(), count * kFrameBytes})) {
            return err;
        }
        for (size_t i = 0; i < count; ++i) {
            on_frame(std::span<const uint8_t, kFrameBytes>(&buffer[i * kFrameBytes], kFrameBytes));
        }
        frames -= count;
    }
    return core_os::kOk;
}

/// One axis's raw samples while the bias is measured.
struct AxisStats {
    int64_t sum = 0, squares = 0;
    void add(int16_t raw)
    {
        sum += raw;
        squares += int64_t{raw} * raw;
    }
    float mean() const { return static_cast<float>(sum) / static_cast<float>(kBiasSamples); }
    /// Whether one sigma is at most `limit`, in raw units.
    bool within(float limit) const
    {
        constexpr auto kCount = static_cast<int64_t>(kBiasSamples);
        const float n_sigma2 = static_cast<float>(kCount * squares - sum * sum); // (count * sigma)²
        return n_sigma2 <= limit * limit * static_cast<float>(kCount * kCount);
    }
};
struct BiasStats {
    std::array<AxisStats, 3> gyro, accel;
};

/// Averages the sensor at `kBiasHz` with `config`'s ranges and filter. The
/// caller writes the configuration back.
core_os::Err measure(Driver &driver, Config config, BiasStats &out)
{
    config.sample_rate_div = static_cast<uint8_t>(config.gyroOutputHz() / kBiasHz - 1U);
    core_os::Err err = core_os::kOk;
    if ((err = driver.writeConfig(config)) || (err = driver.restartFifo())) {
        return err;
    }
    constexpr size_t kTotal = kBiasDropped + kBiasSamples;
    size_t seen = 0;
    for (size_t polls = 1; seen < kTotal; ++polls) {
        driver.delayMs(kBiasPollMs);
        FifoLevel level;
        if ((err = driver.readLevel(level))) {
            return err;
        }
        // A poll brings at least 4 samples. A sensor that gives half of that has stopped.
        if (level.kind == FifoLevel::Kind::Overflow || seen + level.frames + 4U < 2U * polls) {
            return kMismatch;
        }
        err = forEachFrame(driver, std::min(level.frames, kTotal - seen),
                           [&](std::span<const uint8_t, kFrameBytes> frame) {
            if (seen++ < kBiasDropped) {
                return;
            }
            const RawFrame raw = rawFrame(frame);
            for (size_t i = 0; i < 3; ++i) {
                out.gyro[i].add(raw.gyro[i]);
                out.accel[i].add(raw.accel[i]);
            }
        });
        if (err) {
            return err;
        }
    }
    return core_os::kOk;
}
} // namespace

uint32_t stallTimeUs(uint32_t sample_us, uint32_t tick_us)
{
    const uint64_t derived = 3ULL * std::max(sample_us, tick_us) + 2ULL * tick_us;
    return static_cast<uint32_t>(std::min<uint64_t>(UINT32_MAX, std::max<uint64_t>(kMinStallUs, derived)));
}

mod_bus::RegisterBudget Mpu6050::budget(uint32_t period_us) const
{
    const size_t frames = std::min<size_t>(kMaxFrames, period_us / config().samplePeriodUs() + 1U);
    const size_t reads = (frames + kFramesPerRead - 1U) / kFramesPerRead;
    return {.transfers = 1U + reads + 1U, .bytes = 2U + frames * kFrameBytes + 4U};
}

core_os::Err Mpu6050::init(InitFailure &failure)
{
    const auto err = m_driver.start(config(), failure);
    m_phase = Phase::Sampling;
    m_started = false;
    return err;
}

int64_t Mpu6050::stallUs(const TickInfo &tick) const
{
    return stallTimeUs(config().samplePeriodUs(), tick.period_us);
}

ReadOutcome Mpu6050::readSample(const TickInfo &tick, Sample &out)
{
    if (m_phase != Phase::Sampling) {
        return reinitStep(tick, out);
    }
    if (!m_started) {
        enterSampling(tick.now_us);
    }
    return sample(tick, out);
}

ReadOutcome Mpu6050::sample(const TickInfo &tick, Sample &out)
{
    const int64_t now = tick.now_us;
    if (m_restart_fifo) {
        if (const auto err = m_driver.restartFifo()) {
            return transferFailed(err, now);
        }
        m_restart_fifo = false;
        m_synced = false;
        m_misaligned = 0;
        m_counted_us = now;
        m_last_frame_us = now;
        return ReadOutcome::notReady();
    }
    if (now - m_last_readback_us >= kReadbackUs) {
        m_last_readback_us = now;
        const auto err = readback();
        if (err == kMismatch) {
            startReinit(now);
            return ReadOutcome::notReady();
        }
        if (err) {
            return transferFailed(err, now);
        }
    }
    FifoLevel level;
    if (const auto err = m_driver.readLevel(level)) {
        return transferFailed(err, now);
    }
    if (level.kind == FifoLevel::Kind::Overflow) {
        // The oldest bytes are gone, and 1024 isn't a multiple of a frame (imu_i2c/D-59).
        core_os::countDiag(codes::kFifoOverflow, 1, m_instance);
        m_restart_fifo = true;
        return ReadOutcome::notReady();
    }
    m_misaligned = level.kind == FifoLevel::Kind::Misaligned ? m_misaligned + 1U : 0U;
    if (m_misaligned >= kFailuresForReinit) {
        startReinit(now);
        return ReadOutcome::notReady();
    }
    if (level.frames != 0U) {
        return readFrames(tick, level.frames, out);
    }
    if (m_misaligned == 0U) {
        m_counted_us = now;
    }
    if (now - m_last_frame_us > stallUs(tick)) {
        if (!m_stalled) {
            m_stalled = true;
            core_os::raiseDiag(codes::kStalled, m_instance);
        }
        startReinit(now);
        return ReadOutcome::notReady();
    }
    return ReadOutcome::noNewData();
}

ReadOutcome Mpu6050::readFrames(const TickInfo &tick, size_t frames, Sample &out)
{
    // The newest sample was measured after the previous count, and less than one
    // period before this one. Inside that, it follows the last one by the
    // nominal period, so the loop's jitter stays out of the time steps, and a
    // sensor clock that is off is followed (imu_i2c/D-60).
    const int64_t sample_us = config().samplePeriodUs();
    const auto count = static_cast<int64_t>(frames);
    const int64_t earliest_us = std::clamp(m_counted_us, tick.now_us - sample_us, tick.now_us);
    int64_t start_us = m_newest_us;
    int64_t newest_us = std::clamp(m_newest_us + count * sample_us, earliest_us, tick.now_us);
    if (!m_synced) {
        newest_us = earliest_us + (tick.now_us - earliest_us) / 2;
        start_us = std::max(m_newest_us, newest_us - count * sample_us);
    }
    m_filter.configure({.sample_period_s = static_cast<float>(sample_us) * 1e-6F,
                        .gain = m_state.fusion.gain,
                        .accel_rejection_deg = m_state.fusion.accel_rejection_deg});
    const auto &offsets = m_state.mpu6050.offsets;
    const int64_t gap_us = stallUs(tick);
    bool any_saturated = false;
    int64_t index = 0;
    const auto err = forEachFrame(m_driver, frames, [&](std::span<const uint8_t, kFrameBytes> frame) {
        const auto decoded = decodeFrame(frame, config(), out);
        for (size_t i = 0; i < 3; ++i) {
            out.gyro[i] -= offsets.gyro_bias[i];
            out.accel[i] -= offsets.accel_offset[i];
        }
        any_saturated = any_saturated || decoded.saturated();
        fuse(start_us + (newest_us - start_us) * ++index / count, gap_us, decoded.gyro_saturated, out);
    });
    if (err) {
        m_restart_fifo = true; // the FIFO may have given up part of a frame
        return transferFailed(err, tick.now_us);
    }
    orient(out);
    m_synced = true;
    m_counted_us = tick.now_us;
    m_failures = 0;
    m_last_frame_us = tick.now_us;
    if (any_saturated) {
        core_os::countDiag(codes::kSaturated, 1, m_instance); // the sample stays valid (imu_i2c/D-35)
    }
    if (m_stalled) {
        m_stalled = false;
        core_os::clearDiag(codes::kStalled, m_instance);
    }
    return ReadOutcome::freshAt(newest_us);
}

void Mpu6050::fuse(int64_t at_us, int64_t gap_us, bool gyro_saturated, const Sample &sample)
{
    auto gyro = sample.gyro;
    auto accel = sample.accel;
    m_state.gyro_divisors.apply(gyro);
    m_state.accel_divisors.apply(accel);
    const int64_t elapsed_us = at_us - m_newest_us;
    if (!m_fusing || elapsed_us > gap_us) {
        m_filter.relevel(accel);
        m_fusing = true;
    } else {
        m_filter.update(gyro, accel, static_cast<float>(elapsed_us) * 1e-6F, gyro_saturated);
    }
    m_newest_us = at_us;
}

void Mpu6050::orient(Sample &out) const
{
    auto accel = out.accel;
    m_state.accel_divisors.apply(accel);
    const auto orientation = m_filter.orientation(accel);
    out.yaw = orientation.yaw;
    out.pitch = orientation.pitch;
    out.roll = orientation.roll;
    out.quaternion = orientation.quaternion;
    out.gravity = orientation.gravity;
    out.linear_accel = orientation.linear_accel;
}

core_os::Err Mpu6050::readback()
{
    const bool running = m_readback_running;
    m_readback_running = !running;
    return running ? m_driver.checkRunning() : m_driver.checkConfig(config());
}

ReadOutcome Mpu6050::transferFailed(core_os::Err err, int64_t now_us)
{
    if (++m_failures >= kFailuresForReinit) {
        startReinit(now_us);
    }
    return ReadOutcome::failed(err);
}

void Mpu6050::startReinit(int64_t)
{
    core_os::countDiag(codes::kReinit, 1, m_instance);
    m_phase = Phase::Reset;
    m_failures = 0;
}

void Mpu6050::failAttempt(int64_t now_us)
{
    m_phase = Phase::RetryWait;
    m_step_us = now_us;
}

void Mpu6050::enterSampling(int64_t now_us)
{
    m_phase = Phase::Sampling;
    m_started = true;
    m_failures = 0;
    m_restart_fifo = true;
    m_fusing = false;
    m_readback_running = false;
    m_last_readback_us = now_us;
}

ReadOutcome Mpu6050::reinitStep(const TickInfo &tick, Sample &out)
{
    const int64_t now = tick.now_us;
    core_os::Err err = core_os::kOk;
    switch (m_phase) {
    case Phase::RetryWait:
        if (now - m_step_us < kRetryUs) {
            return ReadOutcome::notReady();
        }
        startReinit(now); // the next attempt, counted
        [[fallthrough]];
    case Phase::Reset:
        if ((err = m_driver.reset())) { break; }
        m_phase = Phase::ResetWait;
        m_step_us = now;
        return ReadOutcome::notReady();
    case Phase::ResetWait:
        if (now - m_step_us < kResetWaitUs) {
            return ReadOutcome::notReady();
        }
        if ((err = m_driver.wake())) { break; }
        m_phase = Phase::Config;
        return ReadOutcome::notReady();
    case Phase::Config:
        if ((err = m_driver.writeConfig(config()))) { break; }
        m_phase = Phase::FifoSources;
        return ReadOutcome::notReady();
    case Phase::FifoSources:
        if ((err = m_driver.selectFifoSources())) { break; }
        m_phase = Phase::Readback;
        return ReadOutcome::notReady();
    case Phase::Readback:
        err = m_driver.checkConfig(config());
        if (err == kMismatch) {
            failAttempt(now);
            return ReadOutcome::notReady();
        }
        if (err) { break; }
        m_phase = Phase::Settle;
        m_step_us = now;
        return ReadOutcome::notReady();
    case Phase::Settle:
        if (now - m_step_us < kSettleUs) {
            return ReadOutcome::notReady();
        }
        enterSampling(now);
        return sample(tick, out); // starts the FIFO
    case Phase::Sampling:
        break;
    }
    // A failed transfer ends the attempt; ReadFailed latches until a sample is published.
    failAttempt(now);
    return ReadOutcome::failed(err);
}

core::Status Mpu6050::calibrateGyroBias(core::ActionOut &out)
{
    if (m_phase != Phase::Sampling) { // a reinit is on its way
        return core::Status::fail(core::Result::Busy, core::Detail::WrongState);
    }
    BiasStats stats;
    core_os::Err err = measure(m_driver, config(), stats);
    // Back to the configured rate even after an error. The next tick restarts
    // the FIFO and takes the tilt again, with the heading as it was.
    const core_os::Err restored = m_driver.writeConfig(config());
    m_started = false;
    m_state.status.invalidate(core_os::nowUs());
    if (!err) {
        err = restored;
    }
    if (err) {
        core_os::reportDiag(codes::kActionFailed, err, d::kCalibrateGyroBias, 0, m_instance);
        startReinit(core_os::nowUs());
        return core::Status::fail(core::Result::Fault, core::Detail::BadValue);
    }
    const float lsb_per_dps = config().gyroLsbPerDps();
    const float lsb_per_mps2 = config().accelLsbPerG() / kStandardGravity;
    for (size_t i = 0; i < 3; ++i) {
        if (!stats.gyro[i].within(kRestGyroSigmaDps * lsb_per_dps) ||
            !stats.accel[i].within(kRestAccelSigma * lsb_per_mps2) ||
            std::fabs(stats.gyro[i].mean()) > kRestGyroMeanDps * lsb_per_dps) {
            return core::Status::fail(core::Result::Busy, core::Detail::SensorMoving);
        }
    }
    constexpr std::array<uint16_t, 3> kParams{d::kMpu6050GyroBiasX, d::kMpu6050GyroBiasY, d::kMpu6050GyroBiasZ};
    for (size_t i = 0; i < 3; ++i) {
        const float bias = stats.gyro[i].mean() / lsb_per_dps * (std::numbers::pi_v<float> / 180.0F);
        out.params[out.param_count++] = {kParams[i], drivelink::protocol::defs::f32Bits(bias)};
    }
    return {};
}

core::Status Mpu6050::runAction(uint16_t id, const core::ActionArgs &, core::ActionOut &out)
{
    if (id == d::kCalibrateGyroBias) {
        return calibrateGyroBias(out);
    }
    if (id >= bno055::kCalibrationRead && id <= bno055::kSetMode) {
        return core::Status::fail(core::Result::InvalidArgument, core::Detail::WrongModel); // imu_i2c/D-4, imu_i2c/D-33
    }
    return core::Status::fail(core::Result::InvalidArgument, core::Detail::UnknownRef);
}

} // namespace mod_imu_i2c::mpu6050
