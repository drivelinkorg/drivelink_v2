#include "i2c_sim/bno055.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace i2c_sim {
namespace {
constexpr uint8_t kChipId = 0x00, kPageId = 0x07, kAccelData = 0x08, kMagData = 0x0E, kGyroData = 0x14;
constexpr uint8_t kEulerData = 0x1A, kQuaternionData = 0x20, kLinearData = 0x28, kGravityData = 0x2E;
constexpr uint8_t kTemp = 0x34, kCalibStat = 0x35, kSysStatus = 0x39, kSysErr = 0x3A, kUnitSel = 0x3B;
constexpr uint8_t kOprMode = 0x3D, kSysTrigger = 0x3F, kSic = 0x43, kOffsets = 0x55;
constexpr size_t kOffsetBytes = 22;
constexpr uint8_t kRstSys = 0x20; // SYS_TRIGGER bit 5

/// BNO055 data sheet (BST-BNO055-DS000) 1.6, table 0-2: the gyroscope's noise density (in the condition of its output
/// noise), the accelerometer's output noise density, zero-rate offset, and its change over temperature.
constexpr ImuNoiseFigures kNoise{
    .gyro_density = 0.014F, .accel_density = 150e-6F, .gyro_offset = 1.F, .gyro_offset_per_k = 0.015F};
/// The filters as set at power-on and in every fusion mode (table 3-7), Hz.
constexpr float kGyroHz = 32.F, kAccelHz = 62.5F;
constexpr uint64_t kSampleMs = 10; // the fusion modes' 100 Hz output (§3.6.3)

void put16(std::array<uint8_t, 128> &regs, uint8_t at, float value)
{
    const auto v = static_cast<int16_t>(std::clamp(std::lround(value), -32768L, 32767L));
    regs[at] = static_cast<uint8_t>(v);
    regs[at + 1] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8U);
}

void put3(std::array<uint8_t, 128> &regs, uint8_t at, const std::array<float, 3> &v, float lsb, bool on)
{
    for (size_t i = 0; i < 3; ++i) {
        put16(regs, static_cast<uint8_t>(at + 2 * i), on ? v[i] * lsb : 0.F);
    }
}
} // namespace

void Bno055::powerOn()
{
    regs = {};
    regs[kChipId] = 0xA0;
    ready_at_ms = 0;
    m_calibrated = false;
}

void Bno055::reset()
{
    powerOn();
    ready_at_ms = nowMs() + kResetMs;
}

void Bno055::spontaneousReset() { reset(); }

uint64_t Bno055::nowMs() const
{
    return (m_clock ? static_cast<uint64_t>(m_clock() / 1000) : 0U) + now_ms;
}

core_os::Err Bno055::read(uint8_t reg, std::span<uint8_t> out)
{
    const auto err = transfer(false, reg, out.size());
    if (err) { return err; }
    produce();
    std::copy_n(regs.begin() + reg, out.size(), out.begin());
    return core_os::kOk;
}

core_os::Err Bno055::write(uint8_t reg, std::span<const uint8_t> in)
{
    const auto err = transfer(true, reg, in.size());
    if (err) { return err; }
    if (reg == kOprMode) {
        if (in[0] > 12 || ((regs[reg] & 15) != 0 && in[0] != 0)) { return kBadMode; }
        ready_at_ms = nowMs() + (in[0] == 0 ? 19 : 7);
        if (regs[kSysStatus] != 1) {
            regs[kSysStatus] = in[0] == 0 ? 0 : (in[0] >= 8 ? 5 : 6);
        }
    }
    if (reg == kSysTrigger && (in[0] & kRstSys) != 0U) {
        reset();
        return core_os::kOk;
    }
    if ((regs[kOprMode] & 15) == 0 && reg <= kOffsets + kOffsetBytes - 1 && reg + in.size() > kOffsets) {
        m_calibrated = true; // offsets written in CONFIG (imu_i2c/D-41)
    }
    std::copy(in.begin(), in.end(), regs.begin() + reg);
    return core_os::kOk;
}

core_os::Err Bno055::transfer(bool write, uint8_t reg, size_t length)
{
    if (transfers < trace.size()) { trace[transfers] = {write, reg, length, nowMs()}; }
    ++transfers;
    if (fail_transfer == transfers || (write ? fail_write_reg : fail_read_reg) == reg) { return error; }
    if (nowMs() < ready_at_ms) { ++bad_timing; return kBadTiming; }
    if (reg + length > regs.size()) { return kOutOfRange; }
    if (reg != kPageId && regs[kPageId] != 0) { return kWrongPage; }
    if ((reg == kOffsets || reg == kSic ||
         (write && (reg == kUnitSel || reg == 0x3E || reg == 0x40 || reg == 0x41 || reg == 0x42))) &&
        (regs[kOprMode] & 15) != 0) { return kConfigOnly; }
    return core_os::kOk;
}

void Bno055::produce()
{
    if (motion == nullptr) { return; }
    regs[kCalibStat] = m_calibrated ? 0xFF : 0x00;
    regs[kSysErr] = 0;
    const uint8_t mode = regs[kOprMode] & 15;
    if (mode == 0 || mode > 12) { return; } // CONFIG: the outputs hold their last values
    // Sensors per OPR_MODE (datasheet table 3-3, as the driver's modeAvailability).
    constexpr uint8_t kAcc = 1, kMag = 2, kGyr = 4;
    constexpr std::array<uint8_t, 13> sensors{0, kAcc, kMag, kGyr, kAcc | kMag, kAcc | kGyr, kMag | kGyr,
                                              kAcc | kMag | kGyr, kAcc | kGyr, kAcc | kMag, kAcc | kMag,
                                              kAcc | kMag | kGyr, kAcc | kMag | kGyr};
    const uint8_t on = sensors[mode];
    const bool fusion = mode >= 8;
    // UNIT_SEL: bit 0 accel m/s² (100 LSB) or mg (1 LSB); bit 1 gyro °/s (16
    // LSB) or rad/s (900 LSB); bit 2 Euler ° (16 LSB) or rad (900 LSB);
    // bit 4 temperature °C or °F (1 LSB = 1 °C, 2 °F). The driver selects 0x06.
    const uint8_t units = regs[kUnitSel];
    const float acc = (units & 1U) ? 1000.F / Motion::kGravity : 100.F;
    const float gyr = (units & 2U) ? 900.F : 16.F * 180.F / std::numbers::pi_v<float>;
    const float eul = (units & 4U) ? 900.F : 16.F * 180.F / std::numbers::pi_v<float>;
    const uint64_t t_ms = nowMs();
    const float yaw = motion->yaw(static_cast<int64_t>(t_ms) * 1000);
    // The sensor's own calibration doesn't correct them, and the fused outputs stay exact.
    const auto errors = motion->noise.errors(kNoise, noise_id, t_ms / kSampleMs, kGyroHz, kAccelHz);
    auto rate = motion->gyro();
    const auto gravity = motion->accel();
    auto force = gravity;
    for (size_t i = 0; i < 3; ++i) {
        rate[i] += errors.gyro[i];
        force[i] += errors.accel[i];
    }
    // The earth's field: 20 µT north along the world x axis, 40 µT down, in
    // the sensor frame as it turns (16 LSB/µT).
    const std::array<float, 3> mag{20.F * std::cos(yaw), -20.F * std::sin(yaw), -40.F};
    put3(regs, kAccelData, force, acc, (on & kAcc) != 0U);
    put3(regs, kMagData, mag, 16.F, (on & kMag) != 0U);
    put3(regs, kGyroData, rate, gyr, (on & kGyr) != 0U);
    // Euler heading, roll, pitch; quaternion w, x, y, z (2^14 LSB); linear
    // acceleration and gravity in the accel unit. Only in fusion modes.
    put3(regs, kEulerData, {yaw, 0.F, 0.F}, eul, fusion);
    put16(regs, kQuaternionData, fusion ? std::cos(yaw / 2.F) * 16384.F : 0.F);
    put16(regs, kQuaternionData + 2, 0.F);
    put16(regs, kQuaternionData + 4, 0.F);
    put16(regs, kQuaternionData + 6, fusion ? std::sin(yaw / 2.F) * 16384.F : 0.F);
    put3(regs, kLinearData, errors.accel, acc, fusion);
    put3(regs, kGravityData, gravity, acc, fusion);
    regs[kTemp] = (units & 0x10U) ? 38 : 25; // 25 °C, or 77 °F at 2 °F per LSB
}

} // namespace i2c_sim
