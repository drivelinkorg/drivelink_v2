#include "mod_imu_i2c/mpu6050/model.hpp"

#include <algorithm>

#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "mod_imu_i2c/bno055/state.hpp"

namespace mod_imu_i2c::mpu6050 {
namespace {
namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;
constexpr int64_t kResetWaitUs = static_cast<int64_t>(kResetWaitMs) * 1000;
constexpr int64_t kSettleUs = static_cast<int64_t>(kSettleMs) * 1000;
} // namespace

uint32_t stallTimeUs(uint32_t sample_us, uint32_t tick_us)
{
    const uint64_t derived = 3ULL * std::max(sample_us, tick_us) + 2ULL * tick_us;
    return static_cast<uint32_t>(std::min<uint64_t>(UINT32_MAX, std::max<uint64_t>(kMinStallUs, derived)));
}

core_os::Err Mpu6050::init(InitFailure &failure)
{
    const auto err = m_driver.start(config(), failure);
    m_phase = Phase::Sampling;
    m_started = false;
    m_failures = 0;
    return err;
}

ReadOutcome Mpu6050::readSample(const TickInfo &tick, Sample &out)
{
    if (m_phase != Phase::Sampling) {
        return reinitStep(tick, out);
    }
    if (!m_started) {
        enterSampling(tick.now_us);
    }
    const bool readback_due = m_read_fresh && tick.now_us - m_last_readback_us >= kReadbackUs;
    m_read_fresh = false;
    // The readback takes the sample read's place, only right after a fresh
    // sample, so it never delays catching a stall (imu_i2c/D-24, imu_i2c/D-34).
    return readback_due ? readback(tick.now_us) : sample(tick, out);
}

ReadOutcome Mpu6050::sample(const TickInfo &tick, Sample &out)
{
    std::array<uint8_t, kSampleBytes> burst{};
    if (const auto err = m_driver.readBurst(burst)) {
        return transferFailed(err, tick.now_us);
    }
    m_failures = 0;
    const auto decoded = decodeBurst(burst, config(), out);
    if (!decoded.data_ready) {
        // DATA_RDY stays latched until INT_STATUS is read, so a clear bit
        // means no sample since the last burst; judge the stall only here.
        const uint32_t sample_us = config().samplePeriodUs();
        if (tick.now_us - m_last_ready_us > static_cast<int64_t>(stallTimeUs(sample_us, tick.period_us))) {
            if (!m_stalled) {
                m_stalled = true;
                core_os::raiseDiag(codes::kStalled, m_instance);
            }
            startReinit(tick.now_us);
            return ReadOutcome::notReady();
        }
        return ReadOutcome::noNewData();
    }
    const auto &offsets = m_state.mpu6050.offsets;
    for (size_t i = 0; i < 3; ++i) {
        out.gyro[i] -= offsets.gyro_bias[i];
        out.accel[i] -= offsets.accel_offset[i];
    }
    fuse(tick, decoded.gyro_saturated, out);
    m_last_ready_us = tick.now_us;
    m_read_fresh = true;
    if (decoded.saturated()) {
        core_os::countDiag(codes::kSaturated, 1, m_instance); // the sample stays valid (imu_i2c/D-35)
    }
    if (m_stalled) {
        m_stalled = false;
        core_os::clearDiag(codes::kStalled, m_instance);
    }
    return ReadOutcome::fresh();
}

void Mpu6050::fuse(const TickInfo &tick, bool gyro_saturated, Sample &out)
{
    auto gyro = out.gyro;
    auto accel = out.accel;
    m_state.gyro_divisors.apply(gyro);
    m_state.accel_divisors.apply(accel);
    const uint32_t sample_us = config().samplePeriodUs();
    m_filter.configure({.sample_period_s = static_cast<float>(std::max(sample_us, tick.period_us)) * 1e-6F,
                        .gain = m_state.fusion.gain,
                        .accel_rejection_deg = m_state.fusion.accel_rejection_deg});
    // The rotation during a gap is unknown: take the tilt again, with the nearest heading (imu_i2c/D-48).
    const int64_t elapsed_us = tick.now_us - m_last_ready_us;
    if (!m_fusing || elapsed_us > static_cast<int64_t>(stallTimeUs(sample_us, tick.period_us))) {
        m_filter.relevel(accel);
        m_fusing = true;
    } else {
        m_filter.update(gyro, accel, static_cast<float>(elapsed_us) * 1e-6F, gyro_saturated);
    }
    const auto orientation = m_filter.orientation(accel);
    out.yaw = orientation.yaw;
    out.pitch = orientation.pitch;
    out.roll = orientation.roll;
    out.quaternion = orientation.quaternion;
    out.gravity = orientation.gravity;
    out.linear_accel = orientation.linear_accel;
}

ReadOutcome Mpu6050::readback(int64_t now_us)
{
    m_last_readback_us = now_us;
    const auto err = m_readback_power ? m_driver.checkPower() : m_driver.checkConfig(config());
    m_readback_power = !m_readback_power;
    if (err == kMismatch) {
        m_failures = 0;
        startReinit(now_us);
        return ReadOutcome::notReady();
    }
    if (err) {
        return transferFailed(err, now_us);
    }
    m_failures = 0;
    return ReadOutcome::noNewData();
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
    m_read_fresh = false;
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
    m_read_fresh = false;
    m_fusing = false;
    m_readback_power = false;
    m_last_ready_us = now_us;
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
        m_phase = Phase::DataReady;
        return ReadOutcome::notReady();
    case Phase::DataReady:
        if ((err = m_driver.enableDataReady())) { break; }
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
        return sample(tick, out); // the first read after the settle
    case Phase::Sampling:
        break;
    }
    // A failed transfer ends the attempt; ReadFailed latches until a sample is published.
    failAttempt(now);
    return ReadOutcome::failed(err);
}

core::Status Mpu6050::runAction(uint16_t id, const core::ActionArgs &, core::ActionOut &)
{
    if (id >= bno055::kCalibrationRead && id <= bno055::kSetMode) {
        return core::Status::fail(core::Result::InvalidArgument, core::Detail::WrongModel); // imu_i2c/D-4, imu_i2c/D-33
    }
    return core::Status::fail(core::Result::InvalidArgument, core::Detail::UnknownRef);
}

} // namespace mod_imu_i2c::mpu6050
