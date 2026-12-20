#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "mod_bus/i2c_register_client.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/mpu6050/config.hpp"

// Pure, per-instance MPU6050 register logic over `mod_bus::RegisterDevice`
// (imu_i2c D-1), written from the register map (RM-MPU-6000A-00 rev 4.0;
// design §7 lists the sources and what is left unchecked against rev 4.2).
namespace mod_imu_i2c::mpu6050 {

namespace reg {
inline constexpr uint8_t kSmplrtDiv = 0x19;   ///< Register 25, RM §4.2
inline constexpr uint8_t kConfig = 0x1A;      ///< Register 26, RM §4.3
inline constexpr uint8_t kGyroConfig = 0x1B;  ///< Register 27, RM §4.4
inline constexpr uint8_t kAccelConfig = 0x1C; ///< Register 28, RM §4.5
inline constexpr uint8_t kIntEnable = 0x38;   ///< Register 56, RM §4.16
inline constexpr uint8_t kIntStatus = 0x3A;   ///< Register 58, RM §4.17
inline constexpr uint8_t kAccelXoutH = 0x3B;  ///< Registers 59–64, RM §4.18
inline constexpr uint8_t kTempOutH = 0x41;    ///< Registers 65–66, RM §4.19
inline constexpr uint8_t kGyroXoutH = 0x43;   ///< Registers 67–72, RM §4.20
inline constexpr uint8_t kPwrMgmt1 = 0x6B;    ///< Register 107, RM §4.30
inline constexpr uint8_t kWhoAmI = 0x75;      ///< Register 117, RM §4.34
} // namespace reg

inline constexpr uint8_t kWhoAmIValue = 0x68;    ///< the only identity that starts (D-12)
inline constexpr uint8_t kPwrDeviceReset = 0x80; ///< PWR_MGMT_1.DEVICE_RESET
inline constexpr uint8_t kPwrSleep = 0x40;       ///< PWR_MGMT_1's reset value: asleep
inline constexpr uint8_t kPwrWakePllX = 0x01;    ///< awake, CLKSEL 1: PLL with the X gyro
inline constexpr uint8_t kIntDataReady = 0x01;   ///< INT_ENABLE.DATA_RDY_EN and INT_STATUS.DATA_RDY_INT (D-38)

/// The tick's burst: INT_STATUS (0x3A) through GYRO_ZOUT_L (0x48) (D-9).
inline constexpr size_t kSampleBytes = 15;
/// The wait after DEVICE_RESET (phase-i3.md; RM rev 4.2's reset note).
inline constexpr uint32_t kResetWaitMs = 100;
/// The settle after a reinit before samples count again (gyro start-up is
/// 30 ms, PS rev 3.4 §6.1).
inline constexpr uint32_t kSettleMs = 50;
/// `InitFailed` stages (D-18): 5 identity (arg1 the WHO_AM_I read), 6 config readback.
inline constexpr uint32_t kStageIdentity = 5, kStageConfig = 6;
/// The `esp_err` of a readback that differs from what was written.
inline constexpr core_os::Err kMismatch = -1;

/// Standard gravity, for g to m/s².
inline constexpr float kStandardGravity = 9.80665F;

/// What the burst said, beside the converted sample.
struct Decoded {
    bool data_ready = false; ///< INT_STATUS.DATA_RDY_INT
    bool saturated = false;  ///< some raw accel or gyro axis at +32767 or −32768
};

/// Whether a raw axis is at full scale.
constexpr bool saturated(int16_t raw) { return raw == INT16_MAX || raw == INT16_MIN; }
/// °C = raw/340 + 36.53 (RM §4.19), rounded to an integer like the BNO055 (D-8).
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
