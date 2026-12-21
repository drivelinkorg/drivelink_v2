#include "mod_imu_i2c/mpu6050/config.hpp"

#include "drivelink/protocol/gen/type_imu_i2c.hpp"

namespace mod_imu_i2c::mpu6050 {
namespace {
namespace d = drivelink::protocol::defs::imu_i2c;
}

bool Params::bind(core::InstanceContext &ctx)
{
    return ctx.bindParam(d::kMpu6050GyroRange, &config.gyro_range) &&
           ctx.bindParam(d::kMpu6050AccelRange, &config.accel_range) &&
           ctx.bindParam(d::kMpu6050Dlpf, &config.dlpf) &&
           ctx.bindParam(d::kMpu6050SampleRateDiv, &config.sample_rate_div) &&
           ctx.bindParam(d::kMpu6050GyroBiasX, &offsets.gyro_bias[0]) &&
           ctx.bindParam(d::kMpu6050GyroBiasY, &offsets.gyro_bias[1]) &&
           ctx.bindParam(d::kMpu6050GyroBiasZ, &offsets.gyro_bias[2]) &&
           ctx.bindParam(d::kMpu6050AccelOffsetX, &offsets.accel_offset[0]) &&
           ctx.bindParam(d::kMpu6050AccelOffsetY, &offsets.accel_offset[1]) &&
           ctx.bindParam(d::kMpu6050AccelOffsetZ, &offsets.accel_offset[2]);
}

} // namespace mod_imu_i2c::mpu6050

namespace mod_imu_i2c::mpu6050 {

std::array<uint8_t, 4> Config::registerBytes() const
{
    return {sample_rate_div, static_cast<uint8_t>(dlpf), // CONFIG: EXT_SYNC_SET 0
            static_cast<uint8_t>(static_cast<uint8_t>(gyro_range) << 3U), // FS_SEL, XG/YG/ZG_ST 0
            static_cast<uint8_t>(static_cast<uint8_t>(accel_range) << 3U)}; // AFS_SEL, XA/YA/ZA_ST 0
}

float Config::accelLsbPerG() const
{
    constexpr std::array<float, 4> kLsb{16384.0F, 8192.0F, 4096.0F, 2048.0F};
    return kLsb[static_cast<uint8_t>(accel_range) & 3U];
}

float Config::gyroLsbPerDps() const
{
    constexpr std::array<float, 4> kLsb{131.0F, 65.5F, 32.8F, 16.4F};
    return kLsb[static_cast<uint8_t>(gyro_range) & 3U];
}

uint32_t Config::gyroOutputHz() const { return dlpf == Dlpf::Hz260 ? 8000U : 1000U; }

uint32_t Config::samplePeriodUs() const
{
    const uint32_t hz = gyroOutputHz();
    return ((1U + sample_rate_div) * 1'000'000U + hz - 1U) / hz;
}

} // namespace mod_imu_i2c::mpu6050
