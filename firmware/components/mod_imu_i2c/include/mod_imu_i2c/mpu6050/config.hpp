#pragma once

#include <array>
#include <cstdint>

#include "core/instance.hpp"

namespace mod_imu_i2c::mpu6050 {

// The MPU6050 params of imu.i2c (imu_i2c/D-32). The enum values are the
// register fields they set (design §7, RM rev 4.0 §4.3–§4.5).

/// GYRO_CONFIG FS_SEL: ±250/500/1000/2000 °/s.
enum class GyroRange : uint8_t { Dps250 = 0, Dps500 = 1, Dps1000 = 2, Dps2000 = 3 };
/// ACCEL_CONFIG AFS_SEL: ±2/4/8/16 g.
enum class AccelRange : uint8_t { G2 = 0, G4 = 1, G8 = 2, G16 = 3 };
/// CONFIG DLPF_CFG, named by the accel bandwidth. Hz260 (0) runs the gyro at
/// 8 kHz, the others at 1 kHz; 7 is reserved and not offered.
enum class Dlpf : uint8_t { Hz260 = 0, Hz184 = 1, Hz94 = 2, Hz44 = 3, Hz21 = 4, Hz10 = 5, Hz5 = 6 };

/// The `reboot_required` configuration (imu_i2c/D-15), applied once at start and by
/// each reinit.
struct Config {
    GyroRange gyro_range = GyroRange::Dps500;
    AccelRange accel_range = AccelRange::G4;
    Dlpf dlpf = Dlpf::Hz44;
    uint8_t sample_rate_div = 4;

    /// SMPLRT_DIV, CONFIG, GYRO_CONFIG and ACCEL_CONFIG (0x19–0x1C), the
    /// self-test bits clear.
    std::array<uint8_t, 4> registerBytes() const;
    /// LSB per g at the accel range.
    float accelLsbPerG() const;
    /// LSB per °/s at the gyro range.
    float gyroLsbPerDps() const;
    /// The gyro output rate: 8 kHz for Hz260, 1 kHz otherwise.
    uint32_t gyroOutputHz() const;
    /// One sample period, (1 + SMPLRT_DIV) / the gyro output rate, in µs
    /// (rounded up).
    uint32_t samplePeriodUs() const;
};

/// The live calibration (imu_i2c/D-13, imu_i2c/D-32): subtracted from the converted sample,
/// before the module's divisors.
struct Offsets {
    std::array<float, 3> gyro_bias{};    ///< rad/s
    std::array<float, 3> accel_offset{}; ///< m/s²
};

/// Every MPU6050 param of an instance. Every instance binds them, whatever
/// its model; the BNO055 stores and ignores them (imu_i2c/D-4).
struct Params {
    Config config;
    Offsets offsets;
    bool bind(core::InstanceContext &ctx);
};

} // namespace mod_imu_i2c::mpu6050
