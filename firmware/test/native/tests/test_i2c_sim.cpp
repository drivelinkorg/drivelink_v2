// The simulated I2C sensors (I4, imu_i2c/D-39 to imu_i2c/D-42): the register bus and
// its fault hooks, the motion source, the BNO055's outputs per mode and
// unit, CALIB_STAT, resets, and the MPU6050's samples from the motion.
#include "doctest.h"
#include "i2c_sim/bno055.hpp"
#include "i2c_sim/bus.hpp"
#include "i2c_sim/motion.hpp"
#include "i2c_sim/mpu6050.hpp"
#include "i2c_sim/noise.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace {
using i2c_sim::kNack;
using i2c_sim::kTimeout;
constexpr float kPi = std::numbers::pi_v<float>;

int16_t le16(const uint8_t *p) { return static_cast<int16_t>(p[0] | (p[1] << 8)); }
int16_t be16(const uint8_t *p) { return static_cast<int16_t>((p[0] << 8) | p[1]); }

core_os::Err writeReg(i2c_sim::Bus &bus, uint8_t address, uint8_t reg, uint8_t value)
{
    const std::array<uint8_t, 2> tx{reg, value};
    return bus.transfer(address, tx, {});
}

core_os::Err readRegs(i2c_sim::Bus &bus, uint8_t address, uint8_t reg, std::span<uint8_t> out)
{
    const std::array<uint8_t, 1> tx{reg};
    return bus.transfer(address, tx, out);
}

// One bus with a BNO055 at 0x28 and an MPU6050 at 0x68, both on the motion,
// in simulated time.
struct Rig {
    i2c_sim::Motion motion;
    i2c_sim::Bno055 bno;
    i2c_sim::Mpu6050 mpu;
    i2c_sim::Bus bus;
    Rig()
    {
        bno.motion = &motion;
        mpu.motion = &motion;
        mpu.powerOn();
        REQUIRE(bus.attach(0x28, bno));
        REQUIRE(bus.attach(0x68, mpu));
    }
    /// The BNO055 in `mode` with UNIT_SEL `units`, settled.
    void bnoMode(uint8_t mode, uint8_t units = 0x06)
    {
        REQUIRE(writeReg(bus, 0x28, 0x3B, units) == core_os::kOk);
        REQUIRE(writeReg(bus, 0x28, 0x3D, mode) == core_os::kOk);
        bus.sleep(7);
    }
    std::array<uint8_t, 54> block()
    {
        std::array<uint8_t, 54> out{};
        REQUIRE(readRegs(bus, 0x28, 0x08, out) == core_os::kOk);
        return out;
    }
};
} // namespace

TEST_CASE("i2c_sim bus: absent addresses NACK, attach refuses duplicates and full")
{
    Rig r;
    std::array<uint8_t, 1> out{};
    CHECK(readRegs(r.bus, 0x29, 0x00, out) == kNack);
    CHECK(readRegs(r.bus, 0x69, 0x75, out) == kNack);
    CHECK(r.bus.transfer(0x28, {}, {}) == kNack);
    CHECK_FALSE(r.bus.attach(0x28, r.bno));
    CHECK_FALSE(r.bus.attach(0x07, r.bno));
    CHECK(readRegs(r.bus, 0x28, 0x00, out) == core_os::kOk);
    CHECK(out[0] == 0xA0);
    CHECK(readRegs(r.bus, 0x68, 0x75, out) == core_os::kOk);
    CHECK(out[0] == 0x68);
    i2c_sim::Bus full;
    std::array<i2c_sim::Bno055, i2c_sim::Bus::kMaxDevices + 1> many;
    for (size_t i = 0; i < i2c_sim::Bus::kMaxDevices; ++i) {
        CHECK(full.attach(static_cast<uint8_t>(0x10 + i), many[i]));
    }
    CHECK_FALSE(full.attach(0x50, many.back()));
    CHECK(full.find(0x10) == &many[0]);
    CHECK(full.find(0x50) == nullptr);
}

TEST_CASE("i2c_sim bus: failures, unplug, replug, reset and a held line")
{
    Rig r;
    std::array<uint8_t, 1> out{};
    SUBCASE("the next N transfers fail, then the device answers")
    {
        CHECK(r.bus.failNext(0x68, 2, kTimeout));
        CHECK(readRegs(r.bus, 0x68, 0x75, out) == kTimeout);
        CHECK(readRegs(r.bus, 0x68, 0x75, out) == kTimeout);
        CHECK(readRegs(r.bus, 0x28, 0x00, out) == core_os::kOk); // other addresses unaffected
        CHECK(readRegs(r.bus, 0x68, 0x75, out) == core_os::kOk);
        CHECK(r.bus.failNext(0x28, 5000, kNack));
        unsigned failed = 0;
        while (readRegs(r.bus, 0x28, 0x00, out) == kNack) { ++failed; }
        CHECK(failed == i2c_sim::Bus::kMaxFailures);
        CHECK_FALSE(r.bus.failNext(0x30, 1, kNack));
    }
    SUBCASE("unplug NACKs until replug, which powers the device on")
    {
        REQUIRE(writeReg(r.bus, 0x68, 0x6B, 0x01) == core_os::kOk); // awake
        CHECK_FALSE(r.mpu.asleep());
        CHECK(r.bus.unplug(0x68));
        CHECK(readRegs(r.bus, 0x68, 0x75, out) == kNack);
        CHECK(writeReg(r.bus, 0x68, 0x6B, 0x01) == kNack);
        CHECK(r.bus.replug(0x68));
        CHECK(r.mpu.asleep());
        CHECK(readRegs(r.bus, 0x68, 0x75, out) == core_os::kOk);
        CHECK(r.bus.replug(0x68)); // a plugged device stays as it is
        CHECK_FALSE(r.bus.unplug(0x30));
        CHECK_FALSE(r.bus.replug(0x30));
    }
    SUBCASE("a spontaneous reset")
    {
        REQUIRE(writeReg(r.bus, 0x68, 0x6B, 0x01) == core_os::kOk);
        CHECK(r.bus.reset(0x68));
        CHECK(r.mpu.asleep());
        CHECK_FALSE(r.bus.reset(0x30));
    }
    SUBCASE("a held line times out every transfer until the lines are cleared")
    {
        r.bus.hold(true);
        CHECK(r.bus.held());
        CHECK(readRegs(r.bus, 0x28, 0x00, out) == kTimeout);
        CHECK(readRegs(r.bus, 0x30, 0x00, out) == kTimeout);
        r.bus.clearLines();
        CHECK_FALSE(r.bus.held());
        CHECK(readRegs(r.bus, 0x28, 0x00, out) == core_os::kOk);
    }
    SUBCASE("a device's own error reaches the master as a NACK")
    {
        r.bno.fail_read_reg = 0x00; // the model's own fault code
        CHECK(readRegs(r.bus, 0x28, 0x00, out) == kNack);
        r.bno.fail_read_reg = -1;
        CHECK(writeReg(r.bus, 0x28, 0x3D, 13) == kNack); // the model refuses the mode
    }
}

TEST_CASE("i2c_sim motion: yaw at the set rate, continuous across rate changes, gravity on +z")
{
    i2c_sim::Motion m;
    CHECK(m.rate() == doctest::Approx(0.1F));
    CHECK(m.yaw(0) == doctest::Approx(0.F));
    CHECK(m.yaw(10'000'000) == doctest::Approx(1.F));
    CHECK(m.yaw(100'000'000) == doctest::Approx(std::fmod(10.F, 2 * kPi)).epsilon(1e-4));
    m.setRate(0.F, 10'000'000);
    CHECK(m.yaw(20'000'000) == doctest::Approx(1.F));
    m.setRate(-0.5F, 20'000'000);
    CHECK(m.yaw(24'000'000) == doctest::Approx(2 * kPi - 1.F).epsilon(1e-4)); // wrapped below 0
    CHECK(m.gyro() == std::array<float, 3>{0.F, 0.F, -0.5F});
    CHECK(m.accel()[2] == doctest::Approx(9.80665F));
    CHECK(m.accel()[0] == 0.F);
}

TEST_CASE("i2c_sim BNO055: the outputs per mode, in the units UNIT_SEL selects")
{
    Rig r;
    r.bus.sleep(9'993); // yaw 1 rad once bnoMode has waited its 7 ms
    SUBCASE("NDOF (fusion) in m/s², rad/s and radians")
    {
        r.bnoMode(12);
        const auto b = r.block();
        CHECK(le16(&b[4]) == 981);                      // accel z, 100 LSB per m/s²
        CHECK(le16(&b[6]) == std::lround(20 * std::cos(1.F) * 16)); // mag x, 16 LSB per µT
        CHECK(le16(&b[10]) == -640);                    // mag z
        CHECK(le16(&b[16]) == 90);                      // gyro z, 900 LSB per rad/s
        CHECK(le16(&b[18]) == 900);                     // heading 1 rad
        CHECK(le16(&b[24]) == std::lround(std::cos(0.5F) * 16384)); // quaternion w
        CHECK(le16(&b[30]) == std::lround(std::sin(0.5F) * 16384)); // quaternion z
        CHECK(le16(&b[36]) == 0);                       // linear acceleration z
        CHECK(le16(&b[42]) == 981);                     // gravity z
        CHECK(b[44] == 25);                             // °C
        CHECK(b[45] == 0);                              // CALIB_STAT before any offsets
        CHECK(b[49] == 5);                              // SYS_STATUS fusion
        CHECK(b[51] == 0x06);
        CHECK(b[53] == 12);
        r.bus.sleep(5'000);
        CHECK(le16(&r.block()[18]) == 1350);            // the heading follows the yaw
    }
    SUBCASE("AMG (non-fusion): sensors only")
    {
        r.bnoMode(7);
        const auto b = r.block();
        CHECK(le16(&b[4]) == 981);
        CHECK(le16(&b[10]) == -640);
        CHECK(le16(&b[16]) == 90);
        CHECK(le16(&b[18]) == 0);
        CHECK(le16(&b[24]) == 0);
        CHECK(le16(&b[42]) == 0);
        CHECK(b[49] == 6);
    }
    SUBCASE("IMU (fusion without the magnetometer)")
    {
        r.bnoMode(8);
        const auto b = r.block();
        CHECK(le16(&b[10]) == 0);
        CHECK(le16(&b[16]) == 90);
        CHECK(le16(&b[18]) == 900);
    }
    SUBCASE("ACCONLY: no gyro, no fusion")
    {
        r.bnoMode(1);
        const auto b = r.block();
        CHECK(le16(&b[4]) == 981);
        CHECK(le16(&b[16]) == 0);
        CHECK(le16(&b[18]) == 0);
    }
    SUBCASE("mg, °/s, degrees and °F")
    {
        r.bnoMode(12, 0x11);
        const auto b = r.block();
        CHECK(le16(&b[4]) == 1000);                     // 1 g in mg
        CHECK(le16(&b[16]) == std::lround(0.1F * 180.F / kPi * 16)); // 16 LSB per °/s
        CHECK(le16(&b[18]) == std::lround(180.F / kPi * 16));        // 16 LSB per degree
        CHECK(b[44] == 38);                                          // 77 °F at 2 °F per LSB
    }
    SUBCASE("CONFIG holds the last outputs")
    {
        r.bnoMode(12);
        const auto before = r.block();
        REQUIRE(writeReg(r.bus, 0x28, 0x3D, 0) == core_os::kOk);
        r.bus.sleep(19);
        r.bus.sleep(5'000);
        const auto after = r.block();
        CHECK(le16(&after[18]) == le16(&before[18]));
        CHECK(after[49] == 0);
    }
}

TEST_CASE("i2c_sim BNO055: CALIB_STAT after offsets in CONFIG, offsets and SIC read back, resets")
{
    Rig r;
    std::array<uint8_t, 23> offsets{0x55};
    for (size_t i = 1; i < offsets.size(); ++i) { offsets[i] = static_cast<uint8_t>(i); }
    std::array<uint8_t, 19> sic{0x43};
    for (size_t i = 1; i < sic.size(); ++i) { sic[i] = static_cast<uint8_t>(100 + i); }
    std::array<uint8_t, 22> back{};
    std::array<uint8_t, 18> sic_back{};
    std::array<uint8_t, 1> calib{};

    // Outside CONFIG the offsets are refused and nothing changes.
    r.bnoMode(12);
    CHECK(r.bus.transfer(0x28, offsets, {}) == kNack);
    CHECK(r.block()[45] == 0);
    REQUIRE(writeReg(r.bus, 0x28, 0x3D, 0) == core_os::kOk);
    r.bus.sleep(19);
    REQUIRE(r.bus.transfer(0x28, offsets, {}) == core_os::kOk);
    REQUIRE(r.bus.transfer(0x28, sic, {}) == core_os::kOk);
    REQUIRE(readRegs(r.bus, 0x28, 0x55, back) == core_os::kOk);
    REQUIRE(readRegs(r.bus, 0x28, 0x43, sic_back) == core_os::kOk);
    CHECK(std::equal(back.begin(), back.end(), offsets.begin() + 1));
    CHECK(std::equal(sic_back.begin(), sic_back.end(), sic.begin() + 1));
    REQUIRE(readRegs(r.bus, 0x28, 0x35, calib) == core_os::kOk);
    CHECK(calib[0] == 0xFF);
    r.bnoMode(12);
    CHECK(r.block()[45] == 0xFF);

    SUBCASE("SYS_TRIGGER reset")
    {
        REQUIRE(writeReg(r.bus, 0x28, 0x3F, 0x20) == core_os::kOk);
    }
    SUBCASE("spontaneous reset")
    {
        CHECK(r.bus.reset(0x28));
    }
    // Back to CONFIG with CALIB_STAT 0, answering again after 650 ms.
    CHECK(readRegs(r.bus, 0x28, 0x35, calib) == kNack);
    r.bus.sleep(649);
    CHECK(readRegs(r.bus, 0x28, 0x35, calib) == kNack);
    r.bus.sleep(1);
    REQUIRE(readRegs(r.bus, 0x28, 0x35, calib) == core_os::kOk);
    CHECK(calib[0] == 0);
    std::array<uint8_t, 1> mode{};
    REQUIRE(readRegs(r.bus, 0x28, 0x3D, mode) == core_os::kOk);
    CHECK(mode[0] == 0);
    REQUIRE(readRegs(r.bus, 0x28, 0x55, back) == core_os::kOk);
    CHECK(back[0] == 0);
}

TEST_CASE("i2c_sim BNO055: a real clock adds to the bus sleeps")
{
    static int64_t clock_us = 0;
    i2c_sim::Bno055 bno;
    bno.useClock([] { return clock_us; });
    clock_us = 3'000'000;
    bno.sleep(5);
    CHECK(bno.nowMs() == 3005);
    const std::array<uint8_t, 1> mode{12};
    REQUIRE(bno.write(0x3D, mode) == core_os::kOk);
    std::array<uint8_t, 1> out{};
    CHECK(bno.read(0x3D, out) == i2c_sim::Bno055::kBadTiming);
    clock_us += 7'000;
    CHECK(bno.read(0x3D, out) == core_os::kOk);
}

TEST_CASE("i2c_sim MPU6050: samples follow the motion at the configured ranges")
{
    Rig r;
    std::array<uint8_t, 15> burst{};
    const auto configure = [&](uint8_t gyro_cfg, uint8_t accel_cfg) {
        REQUIRE(writeReg(r.bus, 0x68, 0x6B, 0x01) == core_os::kOk); // wake, PLL X
        REQUIRE(writeReg(r.bus, 0x68, 0x1B, gyro_cfg) == core_os::kOk);
        REQUIRE(writeReg(r.bus, 0x68, 0x1C, accel_cfg) == core_os::kOk);
        REQUIRE(writeReg(r.bus, 0x68, 0x38, 0x01) == core_os::kOk); // DATA_RDY_EN
        r.mpu.advance(10'000);
        REQUIRE(readRegs(r.bus, 0x68, 0x3A, burst) == core_os::kOk);
        CHECK((burst[0] & 1U) == 1U);
    };
    SUBCASE("±250 °/s and ±2 g")
    {
        configure(0x00, 0x00);
        CHECK(be16(&burst[5]) == 16384);
        CHECK(be16(&burst[1]) == 0);
        CHECK(be16(&burst[13]) == std::lround(0.1F * 180.F / kPi * 131.F));
        CHECK(be16(&burst[7]) == std::lround((25.F - 36.53F) * 340.F));
    }
    SUBCASE("±2000 °/s and ±16 g")
    {
        configure(0x18, 0x18);
        CHECK(be16(&burst[5]) == 2048);
        CHECK(be16(&burst[13]) == std::lround(0.1F * 180.F / kPi * 16.375F));
    }
    SUBCASE("at rest")
    {
        r.motion.setRate(0.F, 0);
        configure(0x00, 0x08);
        CHECK(be16(&burst[5]) == 8192);
        CHECK(be16(&burst[13]) == 0);
    }
    SUBCASE("without a motion, the raw values")
    {
        r.mpu.motion = nullptr;
        r.mpu.gyro = {1, 2, 3};
        configure(0x00, 0x00);
        CHECK(be16(&burst[5]) == 8192);
        CHECK(be16(&burst[13]) == 3);
        CHECK(be16(&burst[7]) == -521);
    }
}

namespace {
// An awake MPU6050 at 1 kHz with accel, temperature and gyro in its FIFO.
// Every sample carries its own number in accel X.
struct FifoRig : Rig {
    int16_t number = 0;
    FifoRig()
    {
        mpu.motion = nullptr;
        mpu.before_sample = [this](int64_t) { mpu.accel[0] = ++number; };
        set(0x6B, 0x01);
        set(0x1A, 0x03);
        set(0x23, 0xF8);
        set(0x6A, 0x04);
        set(0x6A, 0x40);
    }
    void set(uint8_t reg, uint8_t value) { REQUIRE(writeReg(bus, 0x68, reg, value) == core_os::kOk); }
    unsigned count()
    {
        std::array<uint8_t, 2> out{};
        REQUIRE(readRegs(bus, 0x68, 0x72, out) == core_os::kOk);
        return static_cast<unsigned>(out[0]) << 8U | out[1];
    }
    std::array<uint8_t, 14> frame()
    {
        std::array<uint8_t, 14> out{};
        REQUIRE(readRegs(bus, 0x68, 0x74, out) == core_os::kOk);
        return out;
    }
};
} // namespace

TEST_CASE("i2c_sim MPU6050 FIFO: every sample enters as a 14-byte frame in register order")
{
    FifoRig r;
    r.mpu.gyro = {11, 12, 13};
    r.mpu.advance(3'000);
    CHECK(r.mpu.samples() == 3U);
    CHECK(r.count() == 42U);
    for (int16_t n = 1; n <= 3; ++n) {
        const auto f = r.frame();
        CHECK(be16(&f[0]) == n);
        CHECK(be16(&f[4]) == 8192);
        CHECK(be16(&f[6]) == -521);
        CHECK(be16(&f[8]) == 11);
        CHECK(be16(&f[12]) == 13);
    }
    CHECK(r.count() == 0U);
    const auto empty = r.frame(); // the last byte again
    CHECK(std::ranges::all_of(empty, [](uint8_t b) { return b == 13; }));

    r.set(0x23, 0x08); // accel alone
    r.mpu.advance(1'000);
    CHECK(r.count() == 6U);
    r.set(0x6A, 0x00); // off: the content stays, and nothing enters
    r.mpu.advance(5'000);
    CHECK(r.count() == 6U);
}

TEST_CASE("i2c_sim MPU6050 FIFO: a full FIFO loses its oldest bytes and its frame boundaries")
{
    FifoRig r;
    r.mpu.advance(73'000);
    CHECK(r.count() == 1022U);
    r.mpu.advance(1'000);
    CHECK(r.count() == 1024U);
    std::array<uint8_t, 2> split{};
    REQUIRE(readRegs(r.bus, 0x68, 0x74, split) == core_os::kOk);
    CHECK(be16(split.data()) != 1); // frame 1 and part of frame 2 are gone

    // A long gap gives the same bytes as stepping through it.
    FifoRig stepped, jumped;
    stepped.mpu.before_sample = jumped.mpu.before_sample = nullptr;
    for (unsigned i = 0; i < 5'000; ++i) { stepped.mpu.advance(1'000); }
    jumped.mpu.advance(5'000'000);
    CHECK(stepped.mpu.samples() == jumped.mpu.samples());
    CHECK(stepped.count() == jumped.count());
    CHECK(stepped.frame() == jumped.frame());
}

TEST_CASE("i2c_sim MPU6050 FIFO: the reset needs the FIFO off, and a DEVICE_RESET stops it")
{
    FifoRig r;
    r.mpu.advance(2'000);
    r.set(0x6A, 0x44); // FIFO_EN stays 1
    CHECK(r.count() == 28U);
    r.set(0x6A, 0x04); // FIFO_EN was still 1
    CHECK(r.count() == 28U);
    r.set(0x6A, 0x04);
    CHECK(r.count() == 0U);
    CHECK(r.mpu.reg(0x6A) == 0U); // clears itself
    r.set(0x6A, 0x40);
    r.mpu.advance(2'000);
    r.set(0x6B, 0x80);
    r.mpu.advance(200'000);
    CHECK(r.mpu.reg(0x23) == 0U);
    CHECK(r.count() == 28U); // only a power cycle empties it
    r.mpu.spontaneousReset();
    CHECK(r.count() == 0U);
}

TEST_CASE("i2c_sim MPU6050 FIFO: a read that fails part way, stray bytes, a stall and a clock error")
{
    FifoRig r;
    r.mpu.advance(3'000);
    r.mpu.failFifoRead(5, i2c_sim::kTimeout);
    std::array<uint8_t, 14> out{};
    CHECK(readRegs(r.bus, 0x68, 0x74, out) != core_os::kOk);
    CHECK(r.count() == 37U);
    CHECK(readRegs(r.bus, 0x68, 0x74, out) == core_os::kOk); // one failure only
    r.mpu.strayFifoBytes(3);
    CHECK(r.count() == 26U);
    r.mpu.stall_data_ready = true;
    r.mpu.advance(50'000);
    CHECK(r.count() == 26U);
    r.mpu.stall_data_ready = false;
    r.mpu.period_error_us = 20; // 2 % slow
    r.set(0x19, 0);             // restarts the sampling
    const unsigned before = r.count();
    r.mpu.advance(51'000);
    CHECK(r.count() == before + 50U * 14U);
}

namespace {

/// One axis over many samples.
struct Spread {
    double mean = 0, sigma = 0;
    explicit Spread(const std::vector<double> &values)
    {
        for (const double v : values) { mean += v / static_cast<double>(values.size()); }
        for (const double v : values) { sigma += (v - mean) * (v - mean) / static_cast<double>(values.size()); }
        sigma = std::sqrt(sigma);
    }
};

constexpr size_t kNoiseSamples = 4000;
/// The mean of that many samples is within 5 sigma / sqrt(n), and their spread within 5 / sqrt(2n).
constexpr double kMeanTolerance = 5.0 / 63.0, kSigmaTolerance = 5.0 / 89.0;

/// The MPU6050's raw samples of an axis: `reg` is its high byte. DLPF 44 Hz, 1 kHz, smallest ranges.
std::vector<double> mpuSamples(Rig &r, uint8_t reg, int64_t step_us = 1000, size_t count = kNoiseSamples)
{
    REQUIRE(writeReg(r.bus, 0x68, 0x6B, 0x01) == core_os::kOk);
    REQUIRE(writeReg(r.bus, 0x68, 0x1A, 0x03) == core_os::kOk);
    std::vector<double> out;
    std::array<uint8_t, 2> raw{};
    for (size_t i = 0; i < count; ++i) {
        r.mpu.advance(step_us);
        REQUIRE(readRegs(r.bus, 0x68, reg, raw) == core_os::kOk);
        out.push_back(be16(raw.data()));
    }
    return out;
}

/// The BNO055's samples of an axis in NDOF, one for each 10 ms.
std::vector<double> bnoSamples(Rig &r, uint8_t reg)
{
    r.bnoMode(12);
    std::vector<double> out;
    std::array<uint8_t, 2> raw{};
    for (size_t i = 0; i < kNoiseSamples; ++i) {
        r.bus.sleep(10);
        REQUIRE(readRegs(r.bus, 0x28, reg, raw) == core_os::kOk);
        out.push_back(le16(raw.data()));
    }
    return out;
}

} // namespace

TEST_CASE("i2c_sim noise: the MPU6050's samples have its datasheet's spread and an offset within its tolerance")
{
    Rig r;
    r.motion.setRate(0.F, 0);
    r.motion.noise = {.scale = 1.F, .seed = 3};
    // 131 LSB/(°/s): 0.005 (°/s)/√Hz over 44 Hz. The drift is still over 4 s.
    const Spread gyro(mpuSamples(r, 0x43));
    CHECK(gyro.sigma == doctest::Approx(0.005 * std::sqrt(44.0) * 131.0).epsilon(kSigmaTolerance));
    CHECK(std::abs(gyro.mean) > 131.0); // this seed's offset is above 1 °/s
    CHECK(std::abs(gyro.mean) < (20.0 + 0.32) * 131.0);
    // 16384 LSB/g: 400 µg/√Hz.
    const double sigma = 400e-6 * std::sqrt(44.0) * 16384.0;
    const Spread flat(mpuSamples(r, 0x3B));
    CHECK(flat.sigma == doctest::Approx(sigma).epsilon(kSigmaTolerance));
    CHECK(std::abs(flat.mean) < sigma * kMeanTolerance);
    const Spread down(mpuSamples(r, 0x3F));
    CHECK(std::abs(down.mean - 16384.0) < sigma * kMeanTolerance);
}

TEST_CASE("i2c_sim noise: the BNO055's samples have its datasheet's spread, and its fused outputs stay exact")
{
    Rig r;
    r.motion.setRate(0.F, 0);
    r.motion.noise = {.scale = 2.F, .seed = 3};
    // 900 LSB/(rad/s), 100 LSB/(m/s²), at twice the figures.
    const double dps = std::numbers::pi / 180.0 * 900.0 * 2.0;
    const Spread gyro(bnoSamples(r, 0x14));
    CHECK(gyro.sigma == doctest::Approx(0.014 * std::sqrt(32.0) * dps).epsilon(kSigmaTolerance + 0.03)); // rounded to an LSB
    CHECK(std::abs(gyro.mean) < (1.0 + 0.015) * dps);
    REQUIRE(writeReg(r.bus, 0x28, 0x3D, 0) == core_os::kOk);
    r.bus.sleep(19);
    const Spread accel(bnoSamples(r, 0x08));
    const double sigma = 150e-6 * std::sqrt(62.5) * 9.80665 * 100.0 * 2.0;
    CHECK(accel.sigma == doctest::Approx(sigma).epsilon(kSigmaTolerance + 0.03));
    const auto out = r.block();
    CHECK(le16(&out[0x1A - 0x08]) == 0);     // heading
    CHECK(le16(&out[0x20 - 0x08]) == 16384); // quaternion w
    CHECK(le16(&out[0x32 - 0x08]) == 981);   // gravity z
    CHECK(le16(&out[0x28 - 0x08]) == le16(&out[0])); // linear x is the accelerometer's error alone
}

TEST_CASE("i2c_sim noise: the offset drifts slowly within its bound")
{
    constexpr i2c_sim::ImuNoiseFigures kDriftOnly{
        .gyro_density = 0.F, .accel_density = 0.F, .gyro_offset = 0.F, .gyro_offset_per_k = 0.32F};
    const i2c_sim::ImuNoise noise{.scale = 1.F, .seed = 9};
    const auto at = [&](uint64_t n) { return noise.errors(kDriftOnly, 5, n, 44.F, 44.F).gyro[1] * 180.F / kPi; };
    float largest = 0, step = 0;
    for (uint64_t n = 0; n < i2c_sim::ImuNoise::kDriftSamples; n += 1000) {
        largest = std::max(largest, std::abs(at(n)));
        step = std::max(step, std::abs(at(n + 1000) - at(n)));
    }
    CHECK(largest == doctest::Approx(0.32F).epsilon(0.001));
    CHECK(step < 0.32F * 2.F * kPi * 1000.F / 600'000.F * 1.01F);
    CHECK(noise.errors(kDriftOnly, 5, 123, 44.F, 44.F).accel == std::array<float, 3>{});
}

TEST_CASE("i2c_sim noise: it depends on seed, sensor, axis and sample number, not on the reading pace")
{
    const auto samples = [](uint32_t seed, uint32_t id, uint8_t reg, int64_t step_us) {
        Rig r;
        r.motion.noise = {.scale = 1.F, .seed = seed};
        r.mpu.noise_id = id;
        return mpuSamples(r, reg, step_us, 400);
    };
    const auto first = samples(1, 0, 0x3B, 1000);
    CHECK(samples(1, 0, 0x3B, 1000) == first);
    const auto slow = samples(1, 0, 0x3B, 4000); // every fourth sample
    for (size_t i = 0; i < 100; ++i) {
        CAPTURE(i);
        CHECK(slow[i] == first[4 * i + 3]);
    }
    CHECK(samples(2, 0, 0x3B, 1000) != first);
    CHECK(samples(1, 1, 0x3B, 1000) != first);
    CHECK(samples(1, 0, 0x3D, 1000) != first);
}

TEST_CASE("i2c_sim noise: off, the registers are those of the motion, whatever the seed")
{
    const auto registers = [](uint32_t seed) {
        Rig r;
        r.motion.noise.seed = seed;
        REQUIRE(writeReg(r.bus, 0x68, 0x6B, 0x01) == core_os::kOk);
        r.mpu.advance(10'000);
        std::array<uint8_t, 14> mpu{};
        REQUIRE(readRegs(r.bus, 0x68, 0x3B, mpu) == core_os::kOk);
        r.bnoMode(12);
        return std::pair{mpu, r.block()};
    };
    const auto [mpu, bno] = registers(1);
    CHECK(registers(77) == std::pair{mpu, bno});
    CHECK(be16(&mpu[0]) == 0);
    CHECK(be16(&mpu[4]) == 16384);
    CHECK(be16(&mpu[12]) == 751); // 0.1 rad/s at 131 LSB/(°/s)
    CHECK(le16(&bno[0]) == 0);
    CHECK(le16(&bno[4]) == 981);
    CHECK(le16(&bno[0x18 - 0x08]) == 90);
}
