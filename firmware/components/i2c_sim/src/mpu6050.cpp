#include "i2c_sim/mpu6050.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace i2c_sim {
namespace {
constexpr uint8_t kSmplrtDiv = 0x19, kConfig = 0x1A, kGyroConfig = 0x1B, kAccelConfig = 0x1C;
constexpr uint8_t kFifoEn = 0x23, kIntEnable = 0x38, kIntStatus = 0x3A;
constexpr uint8_t kAccelOut = 0x3B, kTempOut = 0x41, kGyroOut = 0x43, kWhoAmI = 0x75;
constexpr uint8_t kUserCtrl = 0x6A, kFifoCountH = 0x72, kFifoCountL = 0x73, kFifoRw = 0x74;
constexpr uint8_t kUserFifoEn = 0x40, kUserFifoReset = 0x04;
constexpr int64_t kResetUs = 100'000;

/// MPU-6000/MPU-6050 Product Specification (PS-MPU-6000A-00) 3.2, tables 6.1 and 6.2: rate noise spectral density,
/// noise power spectral density, initial ZRO tolerance, and ZRO variation over temperature, +/-20 °/s from 25 °C to
/// either end of -40 to +85 °C, 62.5 K on average.
constexpr ImuNoiseFigures kNoise{
    .gyro_density = 0.005F, .accel_density = 400e-6F, .gyro_offset = 20.F, .gyro_offset_per_k = 20.F / 62.5F};
/// The bandwidth by DLPF_CFG, Hz (RM 4.0 §4.3: the accelerometer's; the gyro's differ by at most 5 %).
constexpr std::array<float, 8> kBandwidth{260.F, 184.F, 94.F, 44.F, 21.F, 10.F, 5.F, 5.F};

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
    m_fifo_count = 0;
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

void Mpu6050::spontaneousReset()
{
    m_fifo_count = 0;
    reset();
}

void Mpu6050::replug()
{
    powerOn();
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

int64_t Mpu6050::actualPeriodUs() const
{
    return std::max<int64_t>(1, static_cast<int64_t>(samplePeriodUs()) + period_error_us);
}

bool Mpu6050::measuring() const { return m_attached && !asleep(); }

void Mpu6050::restartSampling() { m_next_sample_us = now() + actualPeriodUs(); }

void Mpu6050::motionSample(std::array<int16_t, 3> &a, std::array<int16_t, 3> &g, int16_t &t) const
{
    // FS_SEL and AFS_SEL are bits 4:3 (RM 4.0 §4.4, §4.5): 131 LSB/(°/s) and
    // 16384 LSB/g at the smallest range, halved per step.
    const float gyro_lsb = 131.F / static_cast<float>(1U << ((m_regs[kGyroConfig] >> 3U) & 3U));
    const float accel_lsb = 16384.F / static_cast<float>(1U << ((m_regs[kAccelConfig] >> 3U) & 3U));
    const auto rate = motion->gyro();
    const auto force = motion->accel();
    const float bandwidth = kBandwidth[m_regs[kConfig] & 7U];
    const auto errors = motion->noise.errors(kNoise, noise_id, m_samples, bandwidth, bandwidth);
    for (size_t i = 0; i < 3; ++i) {
        g[i] = saturate((rate[i] + errors.gyro[i]) * (180.F / std::numbers::pi_v<float>) * gyro_lsb);
        a[i] = saturate((force[i] + errors.accel[i]) / Motion::kGravity * accel_lsb);
    }
    t = saturate((25.F - 36.53F) * 340.F); // °C = TEMP_OUT/340 + 36.53 (RM 4.0 §4.19)
}

void Mpu6050::latchSample()
{
    ++m_samples;
    if (before_sample) {
        before_sample(m_next_sample_us);
    }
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
        m_regs[kIntStatus] |= 1U; // DATA_RDY_INT, only with DATA_RDY_EN
    }
    if (m_regs[kUserCtrl] & kUserFifoEn) {
        fillFifo();
    }
}

void Mpu6050::fillFifo()
{
    // The enabled sensors in register order (RM §4.7, §4.33): FIFO_EN bit 3
    // accel, 7 temperature, 6 to 4 gyro X, Y and Z.
    const auto push = [this](uint8_t bit, uint8_t from, size_t count) {
        for (size_t i = 0; (m_regs[kFifoEn] & bit) != 0 && i < count; ++i) {
            pushFifo(m_regs[from + i]);
        }
    };
    push(0x08, kAccelOut, 6);
    push(0x80, kTempOut, 2);
    push(0x40, kGyroOut, 2);
    push(0x20, kGyroOut + 2, 2);
    push(0x10, kGyroOut + 4, 2);
}

void Mpu6050::pushFifo(uint8_t byte)
{
    if (m_fifo_count == kFifoBytes) { // full: the oldest byte is lost (RM §4.33)
        m_fifo_head = (m_fifo_head + 1) % kFifoBytes;
        --m_fifo_count;
    }
    m_fifo[(m_fifo_head + m_fifo_count++) % kFifoBytes] = byte;
}

uint8_t Mpu6050::popFifo()
{
    if (m_fifo_count != 0) {
        m_fifo_last = m_fifo[m_fifo_head];
        m_fifo_head = (m_fifo_head + 1) % kFifoBytes;
        --m_fifo_count;
    }
    return m_fifo_last;
}

void Mpu6050::strayFifoBytes(size_t count)
{
    catchUp();
    for (size_t i = 0; i < count; ++i) {
        pushFifo(0xA5);
    }
}

void Mpu6050::catchUp()
{
    const int64_t t = now();
    if (!measuring() || stall_data_ready) {
        m_next_sample_us = std::max(m_next_sample_us, t);
        return;
    }
    const int64_t period = actualPeriodUs();
    // After a long gap, only the samples the FIFO can still hold (at least 2 bytes each) matter.
    if (const int64_t behind = (t - m_next_sample_us) / period - static_cast<int64_t>(kFifoBytes); behind > 0) {
        m_samples += static_cast<unsigned>(behind);
        m_next_sample_us += behind * period;
    }
    for (; t >= m_next_sample_us; m_next_sample_us += period) {
        latchSample();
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
    if (reg != kFifoRw && reg + length > m_regs.size()) {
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
        if (r == kWhoAmI || (r >= kIntStatus && r <= kGyroOut + 5) || (r >= kFifoCountH && r <= kFifoRw)) {
            continue; // read-only here
        }
        if (r == kUserCtrl) {
            writeUserCtrl(data[i]);
            continue;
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

void Mpu6050::writeUserCtrl(uint8_t value)
{
    // FIFO_RESET works only while FIFO_EN is 0, taken here as before this
    // write too, and clears itself (RM §4.29).
    if ((value & kUserFifoReset) != 0 && ((value | m_regs[kUserCtrl]) & kUserFifoEn) == 0) {
        m_fifo_count = 0;
    }
    m_regs[kUserCtrl] = static_cast<uint8_t>(value & ~kUserFifoReset);
}

uint8_t Mpu6050::readRegister(uint8_t r)
{
    switch (r) {
    case kFifoCountH: // latches both bytes (RM §4.32)
        m_count_low = static_cast<uint8_t>(m_fifo_count);
        return static_cast<uint8_t>(m_fifo_count >> 8U);
    case kFifoCountL:
        return m_count_low;
    case kFifoRw:
        return popFifo();
    default:
        return m_regs[r];
    }
}

core_os::Err Mpu6050::read(uint8_t reg, std::span<uint8_t> out)
{
    // A burst that reaches FIFO_R_W stays there; the map doesn't say so (imu_i2c/D-59).
    if (const auto err = transfer(false, reg, out.size())) {
        return err;
    }
    if (reg == kFifoRw && m_fifo_fail_err != core_os::kOk) {
        for (size_t i = 0; i < m_fifo_fail_bytes; ++i) {
            (void)popFifo();
        }
        return std::exchange(m_fifo_fail_err, core_os::kOk);
    }
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = readRegister(static_cast<uint8_t>(reg == kFifoRw ? kFifoRw : reg + i));
    }
    if (reg <= kIntStatus && reg + out.size() > kIntStatus) {
        m_regs[kIntStatus] = 0; // reading INT_STATUS clears it (INT_RD_CLEAR 0)
    }
    return core_os::kOk;
}

} // namespace i2c_sim
