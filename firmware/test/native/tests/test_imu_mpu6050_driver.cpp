// The MPU6050 register driver's pure parts (imu_i2c I3, step 3): decoding at
// every range, the temperature formula, saturation, big-endian signs, the
// config bytes and the sample period (design §7).
#include "doctest.h"
#include "mod_imu_i2c/mpu6050/driver.hpp"
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <vector>

namespace {
using namespace mod_imu_i2c::mpu6050;
using mod_imu_i2c::Sample;

// A FIFO frame: accel x/y/z, temperature and gyro x/y/z, big-endian.
std::array<uint8_t, kFrameBytes> frame(std::array<int16_t, 3> accel, int16_t temp, std::array<int16_t, 3> gyro)
{
    std::array<uint8_t, kFrameBytes> out{};
    const auto put = [&](size_t at, int16_t v) {
        out[at] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8U);
        out[at + 1] = static_cast<uint8_t>(v);
    };
    for (size_t i = 0; i < 3; ++i) {
        put(2 * i, accel[i]);
        put(8 + 2 * i, gyro[i]);
    }
    put(6, temp);
    return out;
}

constexpr std::array<float, 4> kAccelLsb{16384.0F, 8192.0F, 4096.0F, 2048.0F};
constexpr std::array<float, 4> kGyroLsb{131.0F, 65.5F, 32.8F, 16.4F};
constexpr float kRad = std::numbers::pi_v<float> / 180.0F;
} // namespace

TEST_CASE("mpu6050 driver: decoding at every accel and gyro range")
{
    for (uint8_t range = 0; range < 4; ++range) {
        CAPTURE(range);
        Config config;
        config.accel_range = static_cast<AccelRange>(range);
        config.gyro_range = static_cast<GyroRange>(range);
        CHECK(config.accelLsbPerG() == kAccelLsb[range]);
        CHECK(config.gyroLsbPerDps() == kGyroLsb[range]);
        const auto lsb_g = static_cast<int16_t>(kAccelLsb[range]);
        Sample s;
        const auto decoded = decodeFrame(frame({lsb_g, static_cast<int16_t>(-lsb_g), 0}, 0, {131, -131, 1000}),
                                         config, s);
        CHECK_FALSE(decoded.saturated());
        CHECK(s.accel[0] == doctest::Approx(kStandardGravity));
        CHECK(s.accel[1] == doctest::Approx(-kStandardGravity));
        CHECK(s.accel[2] == 0.0F);
        CHECK(s.gyro[0] == doctest::Approx(131.0F / kGyroLsb[range] * kRad));
        CHECK(s.gyro[1] == doctest::Approx(-131.0F / kGyroLsb[range] * kRad));
        CHECK(s.gyro[2] == doctest::Approx(1000.0F / kGyroLsb[range] * kRad));
    }
}

TEST_CASE("mpu6050 driver: decoding leaves the other fields of the sample")
{
    Sample s;
    s.quaternion = {0.5F, 0.5F, 0.5F, 0.5F};
    s.mag = {1.0F, 2.0F, 3.0F};
    decodeFrame(frame({1, 2, 3}, 0, {4, 5, 6}), Config{}, s);
    CHECK(s.quaternion == std::array<float, 4>{0.5F, 0.5F, 0.5F, 0.5F});
    CHECK(s.mag == std::array<float, 3>{1.0F, 2.0F, 3.0F});
}

namespace {
// Registers a test scripts: FIFO_COUNT answers from `counts`, writes are kept.
struct ScriptedDevice final : mod_bus::RegisterDevice {
    std::vector<uint16_t> counts;
    std::vector<std::array<uint8_t, 2>> writes;
    size_t reads = 0;
    core_os::Err read(uint8_t reg, std::span<uint8_t> out) override
    {
        REQUIRE(reg == 0x72);
        REQUIRE(out.size() == 2U);
        REQUIRE(reads < counts.size());
        out[0] = static_cast<uint8_t>(counts[reads] >> 8U);
        out[1] = static_cast<uint8_t>(counts[reads++]);
        return 0;
    }
    core_os::Err write(uint8_t reg, std::span<const uint8_t> bytes) override
    {
        writes.push_back({reg, bytes[0]});
        return 0;
    }
    void delayMs(uint32_t) override {}
};
} // namespace

TEST_CASE("mpu6050 driver: FIFO_COUNT gives whole frames, a second look at a part of one, and the overflow")
{
    struct Case { std::vector<uint16_t> counts; FifoLevel::Kind kind; size_t frames; size_t reads; };
    for (const auto &c : {Case{{0}, FifoLevel::Kind::Frames, 0, 1}, Case{{42}, FifoLevel::Kind::Frames, 3, 1},
                          Case{{1008}, FifoLevel::Kind::Frames, 72, 1},
                          Case{{20, 28}, FifoLevel::Kind::Frames, 2, 2}, // the sensor was writing the second
                          Case{{20, 20}, FifoLevel::Kind::Misaligned, 0, 2},
                          Case{{1011}, FifoLevel::Kind::Overflow, 0, 1},
                          Case{{1022}, FifoLevel::Kind::Overflow, 0, 1},
                          Case{{1024}, FifoLevel::Kind::Overflow, 0, 1}}) {
        CAPTURE(c.counts[0]);
        ScriptedDevice device;
        device.counts = c.counts;
        Driver driver(device);
        FifoLevel level;
        CHECK(driver.readLevel(level) == 0);
        CHECK(level.kind == c.kind);
        CHECK(level.frames == c.frames);
        CHECK(device.reads == c.reads);
    }
    ScriptedDevice device;
    CHECK(Driver(device).restartFifo() == 0);
    CHECK(device.writes == std::vector<std::array<uint8_t, 2>>{{0x6A, 0x00}, {0x6A, 0x04}, {0x6A, 0x40}});
}

TEST_CASE("mpu6050 driver: a sample rate above 1 kHz fails stage 7 before any transfer")
{
    struct Case { Dlpf dlpf; uint8_t div; uint32_t hz; };
    for (const auto &c : {Case{Dlpf::Hz260, 0, 8000}, Case{Dlpf::Hz260, 4, 1600}, Case{Dlpf::Hz260, 6, 1142}}) {
        CAPTURE(c.hz);
        ScriptedDevice device;
        mod_imu_i2c::InitFailure failure;
        CHECK(Driver(device).start({.dlpf = c.dlpf, .sample_rate_div = c.div}, failure) != 0);
        CHECK(failure.stage == 7U);
        CHECK(failure.arg1 == c.hz);
        CHECK(device.writes.empty());
    }
}

TEST_CASE("mpu6050 driver: the temperature formula, rounded")
{
    CHECK(temperatureC(0) == 37);          // 36.53
    CHECK(temperatureC(-521) == 35);       // the PS's 35 °C offset: 34.997
    CHECK(temperatureC(-12420) == 0);      // 0.0006
    CHECK(temperatureC(-12580) == 0);      // -0.47
    CHECK(temperatureC(-12700) == -1);     // -0.82
    CHECK(temperatureC(3400) == 47);       // 46.53
    CHECK(temperatureC(INT16_MAX) == 133); // 132.9
    CHECK(temperatureC(INT16_MIN) == -60); // -59.85
    Config config;
    Sample s;
    decodeFrame(frame({}, -521, {}), config, s);
    CHECK(s.temperature == 35);
}

TEST_CASE("mpu6050 driver: saturation at both ends of every axis")
{
    Config config;
    Sample s;
    CHECK_FALSE(decodeFrame(frame({32766, -32767, 0}, INT16_MAX, {32766, -32767, 0}), config, s).saturated());
    for (size_t axis = 0; axis < 6; ++axis) {
        for (const int16_t full : std::initializer_list<int16_t>{INT16_MAX, INT16_MIN}) {
            CAPTURE(axis);
            CAPTURE(full);
            std::array<int16_t, 3> accel{}, gyro{};
            (axis < 3 ? accel[axis] : gyro[axis - 3]) = full;
            const auto decoded = decodeFrame(frame(accel, 0, gyro), config, s);
            CHECK(decoded.saturated());
            CHECK(decoded.accel_saturated == (axis < 3));
            CHECK(decoded.gyro_saturated == (axis >= 3));
        }
    }
    CHECK(saturated(INT16_MAX));
    CHECK(saturated(INT16_MIN));
    CHECK_FALSE(saturated(0));
}

TEST_CASE("mpu6050 driver: big-endian sign handling")
{
    Config config;
    config.accel_range = AccelRange::G2;
    Sample s;
    std::array<uint8_t, kFrameBytes> raw{};
    raw[0] = 0xC0; raw[1] = 0x00; // accel.x = 0xC000 = -16384: -1 g
    raw[2] = 0x00; raw[3] = 0x01; // accel.y = 1
    raw[4] = 0xFF; raw[5] = 0xFF; // accel.z = -1
    raw[6] = 0xFD; raw[7] = 0xF7; // temperature = -521
    decodeFrame(raw, config, s);
    CHECK(s.accel[0] == doctest::Approx(-kStandardGravity));
    CHECK(s.accel[1] == doctest::Approx(kStandardGravity / 16384.0F));
    CHECK(s.accel[2] == doctest::Approx(-kStandardGravity / 16384.0F));
    CHECK(s.temperature == 35);
}

TEST_CASE("mpu6050 driver: the config bytes for every enum value")
{
    Config config;
    CHECK(config.registerBytes() == std::array<uint8_t, 4>{0x04, 0x03, 0x08, 0x08}); // the defaults (imu_i2c/D-32, imu_i2c/D-58)
    for (uint8_t v = 0; v < 4; ++v) {
        config.gyro_range = static_cast<GyroRange>(v);
        config.accel_range = static_cast<AccelRange>(3 - v);
        const auto bytes = config.registerBytes();
        CHECK(bytes[2] == static_cast<uint8_t>(v << 3U));
        CHECK(bytes[3] == static_cast<uint8_t>((3 - v) << 3U));
        CHECK((bytes[2] & 0xE7) == 0); // self-test bits and the reserved bits clear
        CHECK((bytes[3] & 0xE7) == 0);
    }
    for (uint8_t v = 0; v <= 6; ++v) {
        config.dlpf = static_cast<Dlpf>(v);
        CHECK(config.registerBytes()[1] == v); // EXT_SYNC_SET 0
    }
    for (const uint8_t div : std::initializer_list<uint8_t>{0, 1, 7, 99, 255}) {
        config.sample_rate_div = div;
        CHECK(config.registerBytes()[0] == div);
    }
}

TEST_CASE("mpu6050 driver: samplePeriodUs for every DLPF and divider value")
{
    Config config;
    for (uint8_t dlpf = 0; dlpf <= 6; ++dlpf) {
        config.dlpf = static_cast<Dlpf>(dlpf);
        const uint32_t hz = dlpf == 0 ? 8000U : 1000U;
        CHECK(config.gyroOutputHz() == hz);
        for (unsigned div = 0; div <= 255; ++div) {
            config.sample_rate_div = static_cast<uint8_t>(div);
            const double exact = (1.0 + div) * 1e6 / hz;
            CHECK(config.samplePeriodUs() == static_cast<uint32_t>(std::ceil(exact)));
        }
    }
    config.dlpf = Dlpf::Hz260;
    config.sample_rate_div = 0;
    CHECK(config.samplePeriodUs() == 125U);
    config.dlpf = Dlpf::Hz44;
    config.sample_rate_div = 255;
    CHECK(config.samplePeriodUs() == 256'000U);
}
