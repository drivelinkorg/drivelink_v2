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

Decoded decodeBurst(std::span<const uint8_t, kSampleBytes> burst, const Config &config, Sample &out)
{
    Decoded decoded;
    decoded.data_ready = (burst[0] & kIntDataReady) != 0;
    // INT_STATUS at 0x3A, then accel 0x3B–0x40, temperature 0x41–0x42, gyro 0x43–0x48.
    const uint8_t *accel = &burst[reg::kAccelXoutH - reg::kIntStatus];
    const uint8_t *temp = &burst[reg::kTempOutH - reg::kIntStatus];
    const uint8_t *gyro = &burst[reg::kGyroXoutH - reg::kIntStatus];
    const float accel_scale = kStandardGravity / config.accelLsbPerG();
    const float gyro_scale = kRadPerDeg / config.gyroLsbPerDps();
    for (size_t i = 0; i < 3; ++i) {
        const int16_t a = be16(accel + 2 * i);
        const int16_t g = be16(gyro + 2 * i);
        decoded.accel_saturated = decoded.accel_saturated || saturated(a);
        decoded.gyro_saturated = decoded.gyro_saturated || saturated(g);
        out.accel[i] = static_cast<float>(a) * accel_scale;
        out.gyro[i] = static_cast<float>(g) * gyro_scale;
    }
    out.temperature = temperatureC(be16(temp));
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

core_os::Err Driver::checkPower() { return checkByte(reg::kPwrMgmt1, kPwrWakePllX); }

core_os::Err Driver::start(const Config &config, InitFailure &failure)
{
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
    if ((err = wake()) || (err = writeConfig(config)) || (err = enableDataReady()) || (err = checkConfig(config)) ||
        (err = checkPower()) || (err = checkByte(reg::kIntEnable, kIntDataReady))) {
        return err;
    }
    failure = {};
    return core_os::kOk;
}

} // namespace mod_imu_i2c::mpu6050
