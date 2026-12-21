#include "i2c_sim/mpu6050.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace i2c_sim {
namespace {
constexpr uint8_t kSmplrtDiv = 0x19, kConfig = 0x1A, kGyroConfig = 0x1B, kAccelConfig = 0x1C;
constexpr uint8_t kIntEnable = 0x38, kIntStatus = 0x3A;
constexpr uint8_t kAccelOut = 0x3B, kTempOut = 0x41, kGyroOut = 0x43, kWhoAmI = 0x75;
constexpr int64_t kResetUs = 100'000;

void put(std::array<uint8_t, 128> &regs, uint8_t at, int16_t v)
{
    regs[at] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8U);
    regs[at + 1] = static_cast<uint8_t>(v);
}

int16_t saturate(float v)
{
    return static_cast<int16_t>(std::clamp(std::lround(v), -32768L, 32767L));
}
} // namespace

void Mpu6050::powerOn()
{
    reset();
    m_attached = true;
}

void Mpu6050::reset()
{
    m_regs = {};
    m_regs[kPwrMgmt1] = 0x40; // asleep (RM §3)
    m_regs[kWhoAmI] = who_am_i;
    restartSampling();
}

void Mpu6050::spontaneousReset() { reset(); }

void Mpu6050::replug()
{
    m_attached = true;
    reset();
}

int64_t Mpu6050::now() const { return (m_clock ? m_clock() : m_sim_us) + m_slept_us; }

void Mpu6050::setTime(int64_t now_us)
{
    m_sim_us = now_us;
    catchUp();
}

uint32_t Mpu6050::samplePeriodUs() const
{
    const uint32_t hz = (m_regs[kConfig] & 7U) == 0 || (m_regs[kConfig] & 7U) == 7 ? 8000U : 1000U;
    return ((1U + m_regs[kSmplrtDiv]) * 1'000'000U + hz - 1U) / hz;
}

bool Mpu6050::measuring() const { return m_attached && !asleep(); }

void Mpu6050::restartSampling() { m_next_sample_us = now() + samplePeriodUs(); }

void Mpu6050::motionSample(std::array<int16_t, 3> &a, std::array<int16_t, 3> &g, int16_t &t) const
{
    // FS_SEL and AFS_SEL are bits 4:3 (RM 4.0 §4.4, §4.5): 131 LSB/(°/s) and
    // 16384 LSB/g at the smallest range, halved per step.
    const float gyro_lsb = 131.F / static_cast<float>(1U << ((m_regs[kGyroConfig] >> 3U) & 3U));
    const float accel_lsb = 16384.F / static_cast<float>(1U << ((m_regs[kAccelConfig] >> 3U) & 3U));
    const auto rate = motion->gyro();
    const auto force = motion->accel();
    for (size_t i = 0; i < 3; ++i) {
        g[i] = saturate(rate[i] * (180.F / std::numbers::pi_v<float>) * gyro_lsb);
        a[i] = saturate(force[i] / Motion::kGravity * accel_lsb);
    }
    t = saturate((25.F - 36.53F) * 340.F); // °C = TEMP_OUT/340 + 36.53 (RM 4.0 §4.19)
}

void Mpu6050::latchSample()
{
    ++m_samples;
    auto a = accel;
    auto g = gyro;
    int16_t t = temperature;
    if (motion != nullptr) {
        motionSample(a, g, t);
    }
    for (size_t i = 0; i < 3; ++i) {
        put(m_regs, static_cast<uint8_t>(kAccelOut + 2 * i), a[i]);
        put(m_regs, static_cast<uint8_t>(kGyroOut + 2 * i), g[i]);
    }
    put(m_regs, kTempOut, t);
    if (m_regs[kIntEnable] & 1U) {
        m_regs[kIntStatus] |= 1U; // DATA_RDY_INT, only with DATA_RDY_EN (imu_i2c/D-38)
    }
}

void Mpu6050::catchUp()
{
    const int64_t t = now();
    if (!measuring() || stall_data_ready) {
        m_next_sample_us = std::max(m_next_sample_us, t);
        return;
    }
    if (t >= m_next_sample_us) {
        // One latch stands for every sample since: the registers hold the latest.
        latchSample();
        const int64_t period = samplePeriodUs();
        m_next_sample_us += ((t - m_next_sample_us) / period + 1) * period;
    }
}

void Mpu6050::failNext(unsigned count, core_os::Err err)
{
    m_fail_count = count;
    m_fail_err = err;
}

core_os::Err Mpu6050::transfer(bool write, uint8_t reg, size_t length)
{
    catchUp();
    m_trace[m_transfers % m_trace.size()] = {write, reg, length, now()};
    ++m_transfers;
    if (!m_attached) {
        return kNack;
    }
    if (m_fail_count != 0) {
        --m_fail_count;
        return m_fail_err;
    }
    if (m_resets != 0 && now() - m_reset_at_us < kResetUs) {
        ++m_early;
    }
    if (reg + length > m_regs.size()) {
        return kNack;
    }
    return core_os::kOk;
}

core_os::Err Mpu6050::write(uint8_t reg, std::span<const uint8_t> data)
{
    if (const auto err = transfer(true, reg, data.size())) {
        return err;
    }
    const bool config_changed = reg <= kConfig && reg + data.size() > kSmplrtDiv;
    for (size_t i = 0; i < data.size(); ++i) {
        const auto r = static_cast<uint8_t>(reg + i); // auto-increment (PS §9.3)
        if (r == kPwrMgmt1 && (data[i] & 0x80U)) {
            ++m_resets;
            reset(); // DEVICE_RESET: every register back to its default
            m_reset_at_us = now();
            continue;
        }
        if (r == kWhoAmI || (r >= kIntStatus && r <= kGyroOut + 5)) {
            continue; // read-only
        }
        const bool waking = r == kPwrMgmt1 && asleep() && !(data[i] & 0x40U);
        m_regs[r] = r == m_stuck_reg ? m_stuck_value : data[i];
        if (waking) {
            restartSampling();
        }
    }
    if (config_changed) {
        restartSampling();
    }
    return core_os::kOk;
}

core_os::Err Mpu6050::read(uint8_t reg, std::span<uint8_t> out)
{
    if (const auto err = transfer(false, reg, out.size())) {
        return err;
    }
    std::copy_n(m_regs.begin() + reg, out.size(), out.begin());
    if (reg <= kIntStatus && reg + out.size() > kIntStatus) {
        m_regs[kIntStatus] = 0; // reading INT_STATUS clears it (INT_RD_CLEAR 0)
    }
    return core_os::kOk;
}

} // namespace i2c_sim
