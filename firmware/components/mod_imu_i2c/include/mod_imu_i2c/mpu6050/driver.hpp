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
/// GYRO_CONFIG 27 §4.4, ACCEL_CONFIG 28 §4.5, FIFO_EN 35 §4.7, USER_CTRL 106
/// §4.29, PWR_MGMT_1 107 §4.30, FIFO_COUNT 114–115 §4.32, FIFO_R_W 116 §4.33
/// and WHO_AM_I 117 §4.34.
namespace reg {
inline constexpr uint8_t kSmplrtDiv = 0x19, kConfig = 0x1A, kGyroConfig = 0x1B, kAccelConfig = 0x1C;
inline constexpr uint8_t kFifoEn = 0x23, kUserCtrl = 0x6A, kPwrMgmt1 = 0x6B;
inline constexpr uint8_t kFifoCountH = 0x72, kFifoRw = 0x74, kWhoAmI = 0x75;
} // namespace reg

/// WHO_AM_I's value, the only identity that starts (imu_i2c/D-12).
inline constexpr uint8_t kWhoAmIValue = 0x68;
/// PWR_MGMT_1: DEVICE_RESET; the reset value (asleep); awake on the PLL with
/// the X gyro (CLKSEL 1).
inline constexpr uint8_t kPwrDeviceReset = 0x80, kPwrSleep = 0x40, kPwrWakePllX = 0x01;
/// FIFO_EN: temperature, gyro X, Y, Z and accel.
inline constexpr uint8_t kFifoSources = 0xF8;
/// USER_CTRL.FIFO_EN and FIFO_RESET.
inline constexpr uint8_t kUserFifoEn = 0x40, kUserFifoReset = 0x04;

/// One sample in the FIFO: accel, temperature and gyro, in register order (§4.33).
inline constexpr size_t kFrameBytes = 14;
/// The FIFO's size (PS rev 3.4 §7.17).
inline constexpr size_t kFifoBytes = 1024;
/// The most frames one transfer reads. 7 frames take 9.1 ms at 100 kHz, inside
/// the shortest `bus.i2c.timeout_ms`.
inline constexpr size_t kFramesPerRead = 7;
/// More whole frames than this leave no room for another one: an overflow (imu_i2c/D-59).
inline constexpr size_t kMaxFrames = (kFifoBytes - kFrameBytes) / kFrameBytes;
/// The fastest sample rate: the FIFO and the bus can't carry more, and the
/// accel updates at 1 kHz (imu_i2c/D-58).
inline constexpr uint32_t kMaxSampleHz = 1000;
/// The wait after DEVICE_RESET (phase-i3.md; RM rev 4.2's reset note).
inline constexpr uint32_t kResetWaitMs = 100;
/// The settle after a reinit before samples count again (gyro start-up is
/// 30 ms, PS rev 3.4 §6.1).
inline constexpr uint32_t kSettleMs = 50;
/// `InitFailed` stages (imu_i2c/D-18, imu_i2c/D-58): 5 identity (arg1 the WHO_AM_I read), 6 config
/// readback, 7 a sample rate above `kMaxSampleHz` (arg1 the rate in Hz).
inline constexpr uint32_t kStageIdentity = 5, kStageConfig = 6, kStageSampleRate = 7;
/// The `esp_err` of a readback that differs from what was written, and of a
/// configuration or a sensor that can't do what was asked.
inline constexpr core_os::Err kMismatch = -1;

/// Standard gravity, for g to m/s².
inline constexpr float kStandardGravity = 9.80665F;

/// What a frame said, beside the converted sample.
struct Decoded {
    bool accel_saturated = false; ///< some raw accel axis at +32767 or −32768
    bool gyro_saturated = false;  ///< the same for the gyro
    bool saturated() const { return accel_saturated || gyro_saturated; }
};

/// Whether a raw axis is at full scale.
constexpr bool saturated(int16_t raw) { return raw == INT16_MAX || raw == INT16_MIN; }
/// °C = raw/340 + 36.53 (RM §4.19), rounded to an integer like the BNO055 (imu_i2c/D-8).
int32_t temperatureC(int16_t raw);
/// A frame's raw values, big-endian in the FIFO.
struct RawFrame {
    std::array<int16_t, 3> accel{};
    int16_t temperature = 0;
    std::array<int16_t, 3> gyro{};
};
RawFrame rawFrame(std::span<const uint8_t, kFrameBytes> frame);
/// Decodes a FIFO frame into `out`'s accel (m/s²), gyro (rad/s) and temperature
/// (°C) at `config`'s ranges; the other fields of `out` stay as they were.
Decoded decodeFrame(std::span<const uint8_t, kFrameBytes> frame, const Config &config, Sample &out);

/// What FIFO_COUNT says.
struct FifoLevel {
    enum class Kind : uint8_t {
        Frames,     ///< `frames` whole frames, 0 to `kMaxFrames`
        Misaligned, ///< a part of a frame: the sensor is writing one, or the boundaries are lost
        Overflow,   ///< no room for another frame: samples are, or are about to be, lost
    };
    Kind kind = Kind::Frames;
    size_t frames = 0;
};

/// The register steps. Each call makes one bus transfer, except where it says
/// otherwise.
class Driver {
public:
    explicit Driver(mod_bus::RegisterDevice &bus) : m_bus(bus) {}

    /// The blocking start, used only in `start()`, where it may sleep: reset,
    /// wait 100 ms, require WHO_AM_I = 0x68 (stage 5, the value read in arg1,
    /// 0 on a bus error), wake with PLL X, write the config, select the FIFO's
    /// sources, then read back 0x19–0x1C, PWR_MGMT_1 and FIFO_EN (stage 6: a
    /// mismatch is `kMismatch`, a bus error that error). A sample rate above
    /// 1 kHz fails stage 7 before any transfer. The FIFO starts with
    /// `restartFifo()`.
    [[nodiscard]] core_os::Err start(const Config &config, InitFailure &failure);

    void delayMs(uint32_t ms) { m_bus.delayMs(ms); }
    [[nodiscard]] core_os::Err reset() { return writeByte(reg::kPwrMgmt1, kPwrDeviceReset); }
    [[nodiscard]] core_os::Err wake() { return writeByte(reg::kPwrMgmt1, kPwrWakePllX); }
    [[nodiscard]] core_os::Err writeConfig(const Config &config);
    [[nodiscard]] core_os::Err selectFifoSources() { return writeByte(reg::kFifoEn, kFifoSources); }
    /// Reads 0x19–0x1C and compares them with `config`: `kMismatch` when they differ.
    [[nodiscard]] core_os::Err checkConfig(const Config &config);
    /// Reads USER_CTRL and PWR_MGMT_1 and requires a running FIFO and awake on
    /// PLL X: `kMismatch` otherwise.
    [[nodiscard]] core_os::Err checkRunning();
    /// Empties the FIFO and starts it at a frame boundary, in three transfers:
    /// off, reset, on. RM §4.29 resets it only while FIFO_EN is 0.
    [[nodiscard]] core_os::Err restartFifo();
    /// Reads FIFO_COUNT, and once more when the count isn't whole frames,
    /// because the sensor may be writing one.
    [[nodiscard]] core_os::Err readLevel(FifoLevel &out);
    /// Reads whole frames, oldest first: at most `kFramesPerRead`.
    [[nodiscard]] core_os::Err readFrames(std::span<uint8_t> out) { return m_bus.read(reg::kFifoRw, out); }

private:
    [[nodiscard]] core_os::Err writeByte(uint8_t reg, uint8_t value) { return m_bus.write(reg, {&value, 1}); }
    [[nodiscard]] core_os::Err readCount(size_t &bytes);
    [[nodiscard]] core_os::Err checkByte(uint8_t reg, uint8_t expected);
    mod_bus::RegisterDevice &m_bus;
};

} // namespace mod_imu_i2c::mpu6050
