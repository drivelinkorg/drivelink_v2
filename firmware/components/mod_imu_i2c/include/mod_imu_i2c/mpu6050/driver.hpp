#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "mod_bus/i2c_register_client.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/mpu6050/config.hpp"

// Pure, per-instance MPU6050 register logic over `mod_bus::RegisterDevice`
// (imu_i2c/D-1), written from the register map (RM-MPU-6000A-00 rev 4.0;
// design §7 lists the sources and what is left unchecked against rev 4.2).
namespace mod_imu_i2c::mpu6050 {

/// Register addresses (RM rev 4.0): SMPLRT_DIV 25 §4.2, CONFIG 26 §4.3,
/// GYRO_CONFIG 27 §4.4, ACCEL_CONFIG 28 §4.5, INT_ENABLE 56 §4.16,
/// INT_STATUS 58 §4.17, ACCEL_*OUT 59–64 §4.18, TEMP_OUT 65–66 §4.19,
/// GYRO_*OUT 67–72 §4.20, PWR_MGMT_1 107 §4.30 and WHO_AM_I 117 §4.34.
namespace reg {
inline constexpr uint8_t kSmplrtDiv = 0x19, kConfig = 0x1A, kGyroConfig = 0x1B, kAccelConfig = 0x1C;
inline constexpr uint8_t kIntEnable = 0x38, kIntStatus = 0x3A, kAccelXoutH = 0x3B, kTempOutH = 0x41;
inline constexpr uint8_t kGyroXoutH = 0x43, kPwrMgmt1 = 0x6B, kWhoAmI = 0x75;
} // namespace reg

/// WHO_AM_I's value, the only identity that starts (imu_i2c/D-12).
inline constexpr uint8_t kWhoAmIValue = 0x68;
/// PWR_MGMT_1: DEVICE_RESET; the reset value (asleep); awake on the PLL with
/// the X gyro (CLKSEL 1).
inline constexpr uint8_t kPwrDeviceReset = 0x80, kPwrSleep = 0x40, kPwrWakePllX = 0x01;
/// INT_ENABLE.DATA_RDY_EN and INT_STATUS.DATA_RDY_INT (imu_i2c/D-38).
inline constexpr uint8_t kIntDataReady = 0x01;

/// The tick's burst: INT_STATUS (0x3A) through GYRO_ZOUT_L (0x48) (imu_i2c/D-9).
inline constexpr size_t kSampleBytes = 15;
/// The wait after DEVICE_RESET (phase-i3.md; RM rev 4.2's reset note).
inline constexpr uint32_t kResetWaitMs = 100;
/// The settle after a reinit before samples count again (gyro start-up is
/// 30 ms, PS rev 3.4 §6.1).
inline constexpr uint32_t kSettleMs = 50;
/// `InitFailed` stages (imu_i2c/D-18): 5 identity (arg1 the WHO_AM_I read), 6 config readback.
inline constexpr uint32_t kStageIdentity = 5, kStageConfig = 6;
/// The `esp_err` of a readback that differs from what was written.
inline constexpr core_os::Err kMismatch = -1;

/// Standard gravity, for g to m/s².
inline constexpr float kStandardGravity = 9.80665F;

/// What the burst said, beside the converted sample.
struct Decoded {
    bool data_ready = false; ///< INT_STATUS.DATA_RDY_INT
    bool accel_saturated = false; ///< some raw accel axis at +32767 or −32768
    bool gyro_saturated = false;  ///< the same for the gyro
    bool saturated() const { return accel_saturated || gyro_saturated; }
};

/// Whether a raw axis is at full scale.
constexpr bool saturated(int16_t raw) { return raw == INT16_MAX || raw == INT16_MIN; }
/// °C = raw/340 + 36.53 (RM §4.19), rounded to an integer like the BNO055 (imu_i2c/D-8).
int32_t temperatureC(int16_t raw);
/// Decodes the burst into `out`'s accel (m/s²), gyro (rad/s) and temperature
/// (°C) at `config`'s ranges; the other fields of `out` stay as they were.
/// The burst is big-endian, with INT_STATUS first.
Decoded decodeBurst(std::span<const uint8_t, kSampleBytes> burst, const Config &config, Sample &out);

/// The register steps. Each call makes one bus transfer, except `start()`.
class Driver {
public:
    explicit Driver(mod_bus::RegisterDevice &bus) : m_bus(bus) {}

    /// The blocking start, used only in `start()`, where it may sleep: reset,
    /// wait 100 ms, require WHO_AM_I = 0x68 (stage 5, the value read in arg1,
    /// 0 on a bus error), wake with PLL X, write the config, enable Data
    /// Ready, then read back 0x19–0x1C, PWR_MGMT_1 and INT_ENABLE (stage 6:
    /// a mismatch is `kMismatch`, a bus error that error).
    core_os::Err start(const Config &config, InitFailure &failure);

    core_os::Err reset() { return writeByte(reg::kPwrMgmt1, kPwrDeviceReset); }
    core_os::Err wake() { return writeByte(reg::kPwrMgmt1, kPwrWakePllX); }
    core_os::Err writeConfig(const Config &config);
    core_os::Err enableDataReady() { return writeByte(reg::kIntEnable, kIntDataReady); }
    /// Reads 0x19–0x1C and compares them with `config`: `kMismatch` when they differ.
    core_os::Err checkConfig(const Config &config);
    /// Reads PWR_MGMT_1 and requires awake on PLL X: `kMismatch` otherwise.
    core_os::Err checkPower();
    core_os::Err readBurst(std::span<uint8_t, kSampleBytes> out) { return m_bus.read(reg::kIntStatus, out); }

private:
    core_os::Err writeByte(uint8_t reg, uint8_t value) { return m_bus.write(reg, {&value, 1}); }
    core_os::Err checkByte(uint8_t reg, uint8_t expected);
    mod_bus::RegisterDevice &m_bus;
};

} // namespace mod_imu_i2c::mpu6050
