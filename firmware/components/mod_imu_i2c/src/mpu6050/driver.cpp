#include "mod_imu_i2c/mpu6050/driver.hpp"

#include <cmath>
#include <numbers>

namespace mod_imu_i2c::mpu6050 {
namespace {
int16_t be16(const uint8_t *p) { return static_cast<int16_t>(static_cast<uint16_t>((p[0] << 8U) | p[1])); }
constexpr float kRadPerDeg = std::numbers::pi_v<float> / 180.0F;
} // namespace

int32_t temperatureC(int16_t raw)
{
    return static_cast<int32_t>(std::lround(static_cast<float>(raw) / 340.0F + 36.53F));
}

RawFrame rawFrame(std::span<const uint8_t, kFrameBytes> frame)
{
    RawFrame raw;
    for (size_t i = 0; i < 3; ++i) {
        raw.accel[i] = be16(&frame[2 * i]);
        raw.gyro[i] = be16(&frame[8 + 2 * i]);
    }
    raw.temperature = be16(&frame[6]);
    return raw;
}

Decoded decodeFrame(std::span<const uint8_t, kFrameBytes> frame, const Config &config, Sample &out)
{
    Decoded decoded;
    const RawFrame raw = rawFrame(frame);
    const float accel_scale = kStandardGravity / config.accelLsbPerG();
    const float gyro_scale = kRadPerDeg / config.gyroLsbPerDps();
    for (size_t i = 0; i < 3; ++i) {
        decoded.accel_saturated = decoded.accel_saturated || saturated(raw.accel[i]);
        decoded.gyro_saturated = decoded.gyro_saturated || saturated(raw.gyro[i]);
        out.accel[i] = static_cast<float>(raw.accel[i]) * accel_scale;
        out.gyro[i] = static_cast<float>(raw.gyro[i]) * gyro_scale;
    }
    out.temperature = temperatureC(raw.temperature);
    return decoded;
}

core_os::Err Driver::writeConfig(const Config &config)
{
    const auto bytes = config.registerBytes();
    return m_bus.write(reg::kSmplrtDiv, bytes); // auto-increment over 0x19–0x1C (PS §9.3)
}

core_os::Err Driver::checkConfig(const Config &config)
{
    std::array<uint8_t, 4> actual{};
    if (const auto err = m_bus.read(reg::kSmplrtDiv, actual)) {
        return err;
    }
    return actual == config.registerBytes() ? core_os::kOk : kMismatch;
}

core_os::Err Driver::checkByte(uint8_t reg, uint8_t expected)
{
    uint8_t actual = 0;
    if (const auto err = m_bus.read(reg, {&actual, 1})) {
        return err;
    }
    return actual == expected ? core_os::kOk : kMismatch;
}

core_os::Err Driver::checkRunning()
{
    std::array<uint8_t, 2> actual{}; // USER_CTRL, PWR_MGMT_1
    if (const auto err = m_bus.read(reg::kUserCtrl, actual)) {
        return err;
    }
    return actual == std::array{kUserFifoEn, kPwrWakePllX} ? core_os::kOk : kMismatch;
}

core_os::Err Driver::restartFifo()
{
    for (const uint8_t value : {uint8_t{0}, kUserFifoReset, kUserFifoEn}) {
        if (const auto err = writeByte(reg::kUserCtrl, value)) {
            return err;
        }
    }
    return core_os::kOk;
}

core_os::Err Driver::readCount(size_t &bytes)
{
    std::array<uint8_t, 2> count{};
    if (const auto err = m_bus.read(reg::kFifoCountH, count)) {
        return err;
    }
    bytes = static_cast<size_t>(count[0]) << 8U | count[1];
    return core_os::kOk;
}

core_os::Err Driver::readLevel(FifoLevel &out)
{
    size_t bytes = 0;
    auto err = readCount(bytes);
    if (!err && bytes <= kMaxFrames * kFrameBytes && bytes % kFrameBytes != 0) {
        err = readCount(bytes);
    }
    if (err) {
        return err;
    }
    out = {};
    if (bytes > kMaxFrames * kFrameBytes) {
        out.kind = FifoLevel::Kind::Overflow;
    } else if (bytes % kFrameBytes != 0) {
        out.kind = FifoLevel::Kind::Misaligned;
    } else {
        out.frames = bytes / kFrameBytes;
    }
    return core_os::kOk;
}

core_os::Err Driver::start(const Config &config, InitFailure &failure)
{
    if (config.samplePeriodUs() < 1'000'000U / kMaxSampleHz) {
        failure = {kStageSampleRate, config.gyroOutputHz() / (1U + config.sample_rate_div)};
        return kMismatch;
    }
    failure = {kStageIdentity, 0};
    if (const auto err = reset()) {
        return err;
    }
    m_bus.delayMs(kResetWaitMs);
    uint8_t who = 0;
    if (const auto err = m_bus.read(reg::kWhoAmI, {&who, 1})) {
        return err;
    }
    failure.arg1 = who;
    if (who != kWhoAmIValue) {
        return kMismatch;
    }
    failure = {kStageConfig, 0};
    core_os::Err err = core_os::kOk;
    if ((err = wake()) || (err = writeConfig(config)) || (err = selectFifoSources()) || (err = checkConfig(config)) ||
        (err = checkByte(reg::kPwrMgmt1, kPwrWakePllX)) || (err = checkByte(reg::kFifoEn, kFifoSources))) {
        return err;
    }
    failure = {};
    return core_os::kOk;
}

} // namespace mod_imu_i2c::mpu6050
