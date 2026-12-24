// The MPU6050 model of imu.i2c (imu_i2c I3, step 5), over the real bus.i2c
// and the register model in fake_mpu6050: start, samples, saturation,
// recovery with the derived stall time (imu_i2c/D-34) and WrongModel (imu_i2c/D-4).
#include "doctest.h"
#include "fake_bus_master.hpp"
#include "fake_mpu6050.hpp"
#include "imu_test_support.hpp"
#include "instance_record.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "mod_bus/i2c_registers.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_i2c/modules.hpp"
#include "mod_imu_i2c/mpu6050/model.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <numbers>
#include <random>
#include <thread>

namespace {
using namespace mod_imu_i2c::mpu6050;
using mod_imu_i2c::ReadOutcome;
using Kind = ReadOutcome::Kind;
namespace defs = drivelink::protocol::defs;
namespace imu = defs::imu_i2c;
namespace bus = defs::bus_i2c;
namespace codes = defs::diag::codes::imu_i2c;
constexpr uint8_t kMpuModel = static_cast<uint8_t>(mod_imu_i2c::ModelId::Mpu6050);

struct Manual : imu_test::ManualScheduling {
    Manual() : imu_test::ManualScheduling(fake_mpu6050::install) {}
};

uint32_t f32(float v) { return std::bit_cast<uint32_t>(v); }

using imu_test::initFailed;

uint64_t reinits() { return core_os::native::counterTotal(codes::kReinit, 0); }

// The core with a sensor loop at 100 Hz, one bus.i2c and an mpu6050
// imu.i2c at `address`, in real time: the register model follows nowUs().
struct CoreFixture {
    Manual manual;
    core_os::KvStore store;
    std::unique_ptr<core::Core> c;

    explicit CoreFixture(uint8_t address = 0x68, std::vector<core::ParamPair> extra = {},
                         void (*before_boot)() = nullptr)
    {
        for (auto &device : fake_mpu6050::devices) {
            device.useClock(core_os::nowUs);
        }
        std::vector<core::ParamPair> pairs{{imu::kBus, defs::wiringRef(bus::kTypeId, 0)},
                                           {imu::kAddress, address}, {imu::kModel, kMpuModel}};
        pairs.insert(pairs.end(), extra.begin(), extra.end());
        const std::vector<core::persist::StoredInstance> layout{
            {5, 1, 255, "sensor", {{1, 100}, {2, 0}}},
            {bus::kTypeId, 0, 1, "bus", {{bus::kUnit, 0}, {bus::kSda, 8}, {bus::kScl, 9}}},
            {imu::kTypeId, 0, 1, "imu", pairs},
        };
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        if (before_boot) { before_boot(); }
        const std::array<const core::ModuleType *, 2> types{&mod_imu_i2c::kType, &mod_bus::kI2cType};
        c = std::make_unique<core::Core>(core::CoreConfig{});
        REQUIRE(c->init(types).ok());
        REQUIRE(c->boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        REQUIRE(c->start().ok());
    }
    void tick() { c->loop(1).runTick(1); }
    uint32_t signal(uint16_t id)
    {
        auto *r = c->findRecord(imu::kTypeId, 0);
        REQUIRE(r->object != nullptr);
        const auto i = r->itemIndex(id);
        return core::loadValue(r->desc->items[i].type, r->bindings[i].ptr);
    }
    float f(uint16_t id) { return defs::f32FromBits(signal(id)); }
    /// Ticks every 2 ms until a sample is valid and `count` exceeds `after`.
    void untilFresh(uint32_t after = 0)
    {
        for (int i = 0; i < 2000; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            tick();
            if (signal(imu::kValid) && signal(imu::kSampleCount) > after) { return; }
        }
        FAIL("no fresh sample");
    }
};

// The model alone over the real bus.i2c, in simulated time: the core holds
// only the bus, and the test calls the model with each tick's timing.
struct SimFixture {
    Manual manual;
    core_os::KvStore store;
    core::Core c{core::CoreConfig{}};
    mod_bus::I2cRegisterClient client;
    mod_imu_i2c::State state;
    std::unique_ptr<Mpu6050> model;
    fake_mpu6050::Device &device = fake_mpu6050::devices[0];
    int64_t now = 0;
    uint32_t period;
    int64_t last_tick = 0, last_fresh = 0;
    mod_imu_i2c::Sample sample;

    explicit SimFixture(Config config = {}, uint32_t period_us = 10'000) : period(period_us)
    {
        const std::vector<core::persist::StoredInstance> layout{
            {5, 1, 255, "sensor", {{1, 100}, {2, 0}}},
            {bus::kTypeId, 0, 1, "bus", {{bus::kUnit, 0}, {bus::kSda, 8}, {bus::kScl, 9}}},
        };
        const std::array<const core::ModuleType *, 1> types{&mod_bus::kI2cType};
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        REQUIRE(c.init(types).ok());
        REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        REQUIRE(c.start().ok());
        auto *registers = static_cast<mod_bus::I2cRegisters *>(
            c.findRecord(bus::kTypeId, 0)->object->queryInterface(mod_bus::kI2cRegistersInterface));
        REQUIRE(registers != nullptr);
        REQUIRE(registers->attachRegisters(0x68, {.transfers = 1, .bytes = kSampleBytes}) == 0);
        client.bind(*registers, 0x68);
        state.mpu6050.config = config;
        model = std::make_unique<Mpu6050>(0, client, state);
        mod_imu_i2c::InitFailure failure;
        REQUIRE(model->init(failure) == 0);
    }
    /// One tick `us` after the last one; returns its outcome.
    ReadOutcome tickAfter(int64_t us)
    {
        last_tick = now;
        now += us;
        device.setTime(now);
        const auto before = device.transfers();
        const auto outcome = model->readSample({now, period}, sample);
        const auto transfers = device.transfers() - before;
        CHECK(transfers <= 1U); // one register transfer per tick at most (imu_i2c/D-24)
        if (model->phase() == Mpu6050::Phase::Sampling && outcome.kind != Kind::NotReady) {
            CHECK(transfers == 1U);
        }
        if (transfers == 1U) {
            const auto &t = device.transfer(device.transfers() - 1);
            CHECK(t.length <= (t.write ? 4U : kSampleBytes)); // within the attached budget
        }
        if (outcome.kind == Kind::Fresh) { last_fresh = now; }
        return outcome;
    }
    ReadOutcome tick() { return tickAfter(period); }
    /// Ticks until `kind`, at most `limit_us` of simulated time; returns whether it came.
    bool until(Kind kind, int64_t limit_us = 5'000'000)
    {
        const int64_t end = now + limit_us;
        while (now < end) {
            if (tick().kind == kind) { return true; }
        }
        return false;
    }
};
} // namespace

TEST_CASE("mpu6050: start at 0x68 and 0x69: reset, identity, config, Data Ready and readback")
{
    for (const uint8_t address : {0x68, 0x69}) {
        CAPTURE(address);
        CoreFixture f(address);
        CHECK(f.c->instancesFailed() == 0);
        CHECK(initFailed().empty());
        const auto &device = fake_mpu6050::devices[address - 0x68];
        CHECK(device.resets() == 1U);
        CHECK(device.early() == 0U); // 100 ms after the reset before the next transfer
        CHECK(device.reg(0x6B) == kPwrWakePllX);
        CHECK(device.reg(0x38) == kIntDataReady);
        CHECK(device.reg(0x19) == 0x00);
        CHECK(device.reg(0x1A) == 0x03); // hz_44
        CHECK(device.reg(0x1B) == 0x08); // dps_500
        CHECK(device.reg(0x1C) == 0x08); // g_4
        f.untilFresh();
        CHECK(f.signal(imu::kAvailable) == kAvailable);
        CHECK(f.signal(imu::kAvailable) == 0x2BFU);
        CHECK(f.f(imu::kAccelZ) == doctest::Approx(kStandardGravity));
        CHECK(f.f(imu::kQuaternionW) == doctest::Approx(1.0F));
        CHECK(f.f(imu::kGravityZ) == doctest::Approx(kStandardGravity));
        CHECK(std::bit_cast<int32_t>(f.signal(imu::kTemperature)) == 35);
    }
}

TEST_CASE("mpu6050: a BNO055 address fails stage 2 before any bus access")
{
    CoreFixture f(0x28);
    CHECK(f.c->instancesFailed() == 1);
    const auto fails = initFailed();
    REQUIRE(fails.size() == 1U);
    CHECK(fails[0].arg0 == 2U);
    CHECK(fails[0].arg1 == 0x28U);
    CHECK(fake_mpu6050::devices[0].transfers() == 0U);
    CHECK(fake_mpu6050::devices[1].transfers() == 0U);
    CHECK(std::ranges::none_of(fake_bus_master::i2c.calls,
                               [](const fake_bus_master::I2cCall &call) { return call.address == 0x28; }));
}

TEST_CASE("mpu6050: a missing sensor fails stage 5 with arg1 0")
{
    CoreFixture f(0x68, {}, [] { fake_mpu6050::devices[0].unplug(); });
    CHECK(f.c->instancesFailed() == 1);
    CHECK(f.c->arm().detail == core::Detail::StartFailed);
    const auto fails = initFailed();
    REQUIRE(fails.size() == 1U);
    CHECK(fails[0].arg0 == kStageIdentity);
    CHECK(fails[0].arg1 == 0U);
    CHECK(fails[0].err != 0);
}

TEST_CASE("mpu6050: a wrong WHO_AM_I fails stage 5 with the value read")
{
    CoreFixture f(0x68, {}, [] {
        fake_mpu6050::devices[0].who_am_i = 0x70; // an MPU6500, say
        fake_mpu6050::devices[0].powerOn();
    });
    CHECK(f.c->instancesFailed() == 1);
    const auto fails = initFailed();
    REQUIRE(fails.size() == 1U);
    CHECK(fails[0].arg0 == kStageIdentity);
    CHECK(fails[0].arg1 == 0x70U);
    CHECK(fails[0].err == kMismatch);
    CHECK(fake_mpu6050::devices[0].asleep()); // never woken
}

TEST_CASE("mpu6050: a config readback mismatch at start fails stage 6")
{
    CoreFixture f(0x68, {}, [] { fake_mpu6050::devices[0].stick(0x1B, 0x18); });
    CHECK(f.c->instancesFailed() == 1);
    const auto fails = initFailed();
    REQUIRE(fails.size() == 1U);
    CHECK(fails[0].arg0 == kStageConfig);
    CHECK(fails[0].err == kMismatch);
}

TEST_CASE("mpu6050: samples in SI units, offsets then divisors, live bias")
{
    CoreFixture f(0x68, {{imu::kMpu6050GyroBiasX, f32(0.1F)},
                         {imu::kMpu6050AccelOffsetY, f32(-0.2F)},
                         {imu::kCalibrationAccelScaleZ, f32(2.0F)},
                         {imu::kCalibrationGyroScaleY, f32(4.0F)},
                         {imu::kMpu6050AccelRange, 2},   // g_8: 4096 LSB/g
                         {imu::kMpu6050GyroRange, 3}});  // dps_2000: 16.4 LSB/(°/s)
    auto &device = fake_mpu6050::devices[0];
    CHECK(device.reg(0x1B) == 0x18);
    CHECK(device.reg(0x1C) == 0x10);
    device.accel = {2048, -4096, 4096}; // 0.5 g, -1 g, 1 g
    device.gyro = {164, -164, 1640};    // 10, -10, 100 °/s
    device.temperature = 3400;          // 46.53 °C
    f.untilFresh();
    f.untilFresh(f.signal(imu::kSampleCount)); // a sample carrying the new values
    const float rad = std::numbers::pi_v<float> / 180.0F;
    CHECK(f.f(imu::kAccelX) == doctest::Approx(0.5F * kStandardGravity));
    CHECK(f.f(imu::kAccelY) == doctest::Approx(-kStandardGravity + 0.2F));
    CHECK(f.f(imu::kAccelZ) == doctest::Approx(kStandardGravity / 2.0F));
    CHECK(f.f(imu::kGyroX) == doctest::Approx(10.0F * rad - 0.1F));
    CHECK(f.f(imu::kGyroY) == doctest::Approx(-10.0F * rad / 4.0F));
    CHECK(f.f(imu::kGyroZ) == doctest::Approx(100.0F * rad));
    CHECK(std::bit_cast<int32_t>(f.signal(imu::kTemperature)) == 47);
    CHECK(f.signal(imu::kAvailable) == kAvailable);
    // The orientation comes from the published accel (imu_i2c/D-49), which it splits
    // into gravity and linear acceleration.
    float norm2 = 0;
    for (const uint16_t id : {imu::kQuaternionW, imu::kQuaternionX, imu::kQuaternionY, imu::kQuaternionZ}) {
        norm2 += f.f(id) * f.f(id);
    }
    CHECK(norm2 == doctest::Approx(1.0F));
    for (uint16_t axis = 0; axis < 3; ++axis) {
        CHECK(f.f(imu::kGravityX + axis) + f.f(imu::kLinearAccelX + axis) ==
              doctest::Approx(f.f(imu::kAccelX + axis)).epsilon(0.001));
    }

    // gyro_bias_z is live (imu_i2c/D-13): staged, it applies on the next sample.
    core::SetEntry bias{{imu::kTypeId, 0, imu::kMpu6050GyroBiasZ}, f32(1.0F)};
    uint32_t applied = 0;
    core::PendingSet pending;
    REQUIRE(f.c->params().stage({&bias, 1}, {&applied, 1}, pending).ok());
    f.tick();
    REQUIRE(f.c->params().complete(pending, 0).ok());
    f.untilFresh(f.signal(imu::kSampleCount));
    CHECK(f.f(imu::kGyroZ) == doctest::Approx(100.0F * rad - 1.0F));
}

namespace {
constexpr float kDeg = 180.0F / std::numbers::pi_v<float>;
constexpr float kLsbG = 8192.0F;  // the default ±4 g
constexpr float kLsbDps = 65.5F;  // the default ±500 °/s

int16_t raw(float v) { return static_cast<int16_t>(std::lround(v)); }

/// The sensor at rest at this roll and pitch, in degrees.
void tilt(fake_mpu6050::Device &device, float roll, float pitch)
{
    const float r = roll / kDeg, p = pitch / kDeg;
    device.accel = {raw(-kLsbG * std::sin(p)), raw(kLsbG * std::cos(p) * std::sin(r)),
                    raw(kLsbG * std::cos(p) * std::cos(r))};
}

/// Ticks for `us` of simulated time; every outcome is Fresh or NoNewData.
void run(SimFixture &f, int64_t us)
{
    for (const int64_t end = f.now + us; f.now < end;) {
        const auto kind = f.tick().kind;
        REQUIRE((kind == Kind::Fresh || kind == Kind::NoNewData));
    }
}

void checkAngles(const mod_imu_i2c::Sample &s, float yaw, float pitch, float roll, float tolerance = 0.2F)
{
    CHECK(std::fabs(s.yaw * kDeg - yaw) < tolerance);
    CHECK(std::fabs(s.pitch * kDeg - pitch) < tolerance);
    CHECK(std::fabs(s.roll * kDeg - roll) < tolerance);
}
} // namespace

TEST_CASE("mpu6050: the first sample carries the tilt with yaw 0, and it holds")
{
    SimFixture f;
    tilt(f.device, 30, -20);
    REQUIRE(f.until(Kind::Fresh));
    checkAngles(f.sample, 0, -20, 30);
    CHECK(f.sample.gravity[0] == doctest::Approx(f.sample.accel[0]).epsilon(0.001));
    CHECK(std::fabs(f.sample.linear_accel[2]) < 0.01F);
    run(f, 5'000'000);
    checkAngles(f.sample, 0, -20, 30);
}

TEST_CASE("mpu6050: yaw integrates the gyro over the measured time between samples")
{
    // Late ticks and the readback's lost samples don't change the total.
    std::mt19937 rng(6);
    std::uniform_int_distribution<int> late(0, 4);
    for (const uint8_t div : {uint8_t{0}, uint8_t{99}}) { // 1 kHz, and 10 Hz below the tick rate
        CAPTURE(div);
        Config config;
        config.sample_rate_div = div;
        SimFixture f(config);
        f.device.gyro = {0, 0, raw(40 * kLsbDps)}; // from the start, inside the ramp
        REQUIRE(f.until(Kind::Fresh));
        const int64_t first = f.last_fresh;
        while (f.now - first < 4'000'000) {
            f.tickAfter(late(rng) == 0 ? 23'000 : 10'000);
        }
        REQUIRE(f.until(Kind::Fresh));
        checkAngles(f.sample, 40.0F * static_cast<float>(f.last_fresh - first) * 1e-6F, 0, 0, 0.5F);
    }
}

TEST_CASE("mpu6050: the offsets and divisors of the published gyro and accel reach the orientation")
{
    SimFixture f;
    f.device.gyro = {0, 0, raw(40 * kLsbDps)};
    f.device.accel = {raw(kLsbG / 2), 0, raw(kLsbG)};
    f.state.mpu6050.offsets.gyro_bias[2] = 20 / kDeg;
    f.state.gyro_divisors.value[2] = 2.0F; // (40 - 20) / 2 = 10 °/s
    f.state.mpu6050.offsets.accel_offset[0] = kStandardGravity / 4;
    f.state.accel_divisors.value[2] = 0.5F; // 0.25 g over 2 g
    REQUIRE(f.until(Kind::Fresh));
    const float pitch = -std::atan2(0.25F, 2.0F) * kDeg;
    checkAngles(f.sample, 0, pitch, 0);
    const int64_t first = f.last_fresh;
    // The model hands out the offset sample; the module divides it.
    CHECK(f.sample.accel[2] == doctest::Approx(kStandardGravity));
    f.device.accel = {raw(kLsbG / 4), 0, raw(kLsbG / 2)}; // level after both corrections
    REQUIRE(f.until(Kind::Fresh));
    run(f, 3'000'000);
    checkAngles(f.sample, 10.0F * static_cast<float>(f.last_fresh - first) * 1e-6F, 0, 0, 1.0F);
}

TEST_CASE("mpu6050: a reinit, a replug or a long gap keeps the heading and takes the new tilt")
{
    // Pitch alone changes, which leaves the yaw angle as it was (imu_i2c/D-48).
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.gyro = {0, 0, raw(45 * kLsbDps)};
    run(f, 2'000'000);
    f.device.gyro = {};
    run(f, 20'000);
    const float yaw = f.sample.yaw * kDeg;
    REQUIRE(yaw > 80.0F);

    f.device.stall_data_ready = true;
    REQUIRE(f.until(Kind::NotReady));
    tilt(f.device, 0, 35);
    f.device.stall_data_ready = false;
    REQUIRE(f.until(Kind::Fresh));
    CHECK(reinits() == 1U);
    checkAngles(f.sample, yaw, 35, 0);

    f.device.unplug();
    REQUIRE(f.until(Kind::NotReady));
    tilt(f.device, 0, -25);
    f.device.replug();
    REQUIRE(f.until(Kind::Fresh));
    checkAngles(f.sample, yaw, -25, 0);

    // A tick later than the stall time, with a sample waiting: no reinit, and
    // the gyro now says nothing about the turn meanwhile.
    const auto before = reinits();
    tilt(f.device, 0, 15);
    f.device.gyro = {0, 0, raw(45 * kLsbDps)};
    if (f.tickAfter(1'000'000).kind != Kind::Fresh) { // the readback was due, and took the read's place
        REQUIRE(f.tick().kind == Kind::Fresh);
    }
    CHECK(reinits() == before);
    checkAngles(f.sample, yaw, 15, 0);
}

TEST_CASE("mpu6050: each fusion param binds its own field")
{
    const auto record = test_record::make(imu::kDesc, 0);
    mod_imu_i2c::State state;
    const std::array<std::pair<uint16_t, const float *>, 2> params{{
        {imu::kFusionGain, &state.fusion.gain},
        {imu::kFusionAccelRejection, &state.fusion.accel_rejection_deg},
    }};
    float value = 1.0F;
    for (const auto &[id, field] : params) {
        record->shadow[record->itemIndex(id)] = f32(value += 0.25F); // a boot value of its own
    }
    core::InstanceContext ctx(*record);
    REQUIRE(state.bind(ctx));
    value = 1.0F;
    for (const auto &[id, field] : params) {
        CAPTURE(id);
        CHECK(*field == (value += 0.25F));
        CHECK(record->bindings[record->itemIndex(id)].ptr == field); // where a live change goes
    }
}

TEST_CASE("mpu6050: fusion settings apply live")
{
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.gyro = {raw(1 * kLsbDps), 0, 0}; // an uncorrected 1 °/s bias
    run(f, 20'000'000);
    CHECK(f.sample.roll * kDeg == doctest::Approx(2.0F).epsilon(0.05)); // at gain 0.5
    f.state.fusion.gain = 2.0F;
    run(f, 10'000'000);
    CHECK(f.sample.roll * kDeg == doctest::Approx(0.5F).epsilon(0.05));

    // A 0.3 g push: ignored at 10 degrees, followed with the rejection off.
    f.device.gyro = {};
    f.state.fusion.gain = 0.5F;
    run(f, 20'000'000);
    f.device.accel = {raw(0.3F * kLsbG), 0, raw(kLsbG)};
    run(f, 2'000'000);
    CHECK(std::fabs(f.sample.pitch) * kDeg < 0.2F);
    CHECK(f.sample.linear_accel[0] == doctest::Approx(0.3F * kStandardGravity).epsilon(0.02));
    f.state.fusion.accel_rejection_deg = 0.0F;
    run(f, 2'000'000);
    CHECK(f.sample.pitch * kDeg < -8.0F);
}

TEST_CASE("mpu6050: a clipped gyro lets the accel correct the tilt fast, a clipped accel doesn't")
{
    for (const bool gyro_clips : {true, false}) {
        CAPTURE(gyro_clips);
        SimFixture f;
        REQUIRE(f.until(Kind::Fresh));
        run(f, 4'000'000); // past the ramp, so the rejection holds
        if (gyro_clips) {
            f.device.gyro = {0, 0, INT16_MAX};
        } else {
            f.device.accel[0] = INT16_MAX;
        }
        run(f, 20'000);
        f.device.gyro = {};
        tilt(f.device, 40, 0); // a turn the sensor didn't measure
        run(f, 1'000'000);
        if (gyro_clips) {
            CHECK(std::fabs(f.sample.roll * kDeg - 40) < 1.0F);
        } else {
            CHECK(std::fabs(f.sample.roll * kDeg) < 2.0F); // rejected, for up to 5 s
        }
    }
}

TEST_CASE("mpu6050: a saturated axis counts Saturated and the sample stays valid")
{
    CoreFixture f;
    f.untilFresh();
    CHECK(core_os::native::counterTotal(codes::kSaturated, 0) == 0U);
    fake_mpu6050::devices[0].accel[0] = INT16_MIN;
    const auto count = f.signal(imu::kSampleCount);
    f.untilFresh(count);
    f.untilFresh(f.signal(imu::kSampleCount));
    CHECK(f.signal(imu::kValid) == 1U);
    CHECK(core_os::native::counterTotal(codes::kSaturated, 0) >= 1U);
    CHECK(f.f(imu::kAccelX) == doctest::Approx(-4.0F * kStandardGravity));
}

TEST_CASE("mpu6050: BNO055 actions answer WrongModel with no bus transfer")
{
    constexpr std::array<uint16_t, 4> kBno055Actions{imu::kCalibrationRead, imu::kCalibrationWrite, imu::kCalibrationApply, imu::kSetMode};
    {
        CoreFixture f;
        for (const uint16_t id : kBno055Actions) {
            CAPTURE(id);
            core::ActionArgs in;
            core::ActionOut out;
            std::atomic<bool> done{false};
            core::Status status;
            std::thread config([&] {
                status = f.c->runAction({imu::kTypeId, 0, id}, in, out);
                done.store(true, std::memory_order_release);
            });
            while (!done.load(std::memory_order_acquire)) {
                f.tick();
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            config.join();
            CHECK(status.result == core::Result::InvalidArgument);
            CHECK(status.detail == core::Detail::WrongModel);
        }
    }

    // On the model itself: no transfer at all.
    SimFixture sim;
    const auto before = sim.device.transfers();
    core::ActionArgs in;
    core::ActionOut out;
    for (const uint16_t id : kBno055Actions) {
        CHECK(sim.model->runAction(id, in, out).detail == core::Detail::WrongModel);
    }
    CHECK(sim.model->runAction(774, in, out).detail == core::Detail::UnknownRef);
    CHECK(sim.device.transfers() == before);
}

TEST_CASE("mpu6050: the stall time")
{
    CHECK(stallTimeUs(1000, 10'000) == 50'000U);  // 3·10 + 2·10 = 50 ms
    CHECK(stallTimeUs(125, 1000) == 50'000U);     // the 50 ms floor
    CHECK(stallTimeUs(256'000, 10'000) == 788'000U);
    CHECK(stallTimeUs(1000, 100'000) == 500'000U);
    CHECK(stallTimeUs(UINT32_MAX, UINT32_MAX) == UINT32_MAX);
}

TEST_CASE("mpu6050: the stall sweep: no false stall at any DLPF, divider and tick period, a real one caught")
{
    // Every DLPF × every divider × ticks of 1, 10, 20 and 100 ms, with random
    // jitter (late ticks of up to 3 periods, ±20 % timing) and the 1 s
    // readback running. 30 simulated seconds at 10, 20 and 100 ms; at 1 ms,
    // 3 s for every divider and 30 s for every 15th.
    std::mt19937 rng(0x6050);
    std::uniform_real_distribution<double> timing(0.8, 1.2);
    std::uniform_int_distribution<int> late(0, 9);
    unsigned combos = 0;
    for (const uint32_t period : {1'000U, 10'000U, 20'000U, 100'000U}) {
        for (uint8_t dlpf = 0; dlpf <= 6; ++dlpf) {
            for (unsigned div = 0; div <= 255; ++div) {
                Config config;
                config.dlpf = static_cast<Dlpf>(dlpf);
                config.sample_rate_div = static_cast<uint8_t>(div);
                const int64_t seconds = period > 1'000U || div % 15 == 0 ? 30 : 3;
                SimFixture f(config, period);
                const auto reinits_before = reinits();
                unsigned fresh = 0, readbacks = 0;
                const auto readback_reads = [&] {
                    unsigned n = 0;
                    for (size_t i = 0; i < f.device.transfers(); ++i) {
                        if (!f.device.transfer(i).write && f.device.transfer(i).length < kSampleBytes) { ++n; }
                    }
                    return n;
                };
                bool false_stall = false;
                while (f.now < seconds * 1'000'000) {
                    const int elapsed = late(rng) == 0 ? 1 + late(rng) % 3 : 1;
                    const auto us = static_cast<int64_t>(elapsed * static_cast<double>(period) * timing(rng));
                    const auto outcome = f.tickAfter(us);
                    fresh += outcome.kind == Kind::Fresh;
                    if (outcome.kind == Kind::NotReady || outcome.kind == Kind::Failed) {
                        false_stall = true;
                        break;
                    }
                }
                if (seconds == 30 && f.device.transfers() < f.device.trace_capacity()) {
                    readbacks = readback_reads();
                }
                CAPTURE(period);
                CAPTURE(dlpf);
                CAPTURE(div);
                REQUIRE_FALSE(false_stall);
                REQUIRE(reinits() == reinits_before);
                REQUIRE(fresh > 0U);
                if (readbacks != 0U) { CHECK(readbacks >= 2U); }

                // A real stall is caught within T_stall plus one tick.
                f.device.stall_data_ready = true;
                const auto t_stall = stallTimeUs(config.samplePeriodUs(), period);
                bool caught = false;
                for (int i = 0; i < 100'000 && !caught; ++i) {
                    const auto outcome = f.tickAfter(static_cast<int64_t>(static_cast<double>(period) * timing(rng)));
                    caught = outcome.kind == Kind::NotReady;
                }
                REQUIRE(caught);
                CHECK(f.now - f.last_fresh <= static_cast<int64_t>(t_stall) + (f.now - f.last_tick));
                CHECK(reinits() == reinits_before + 1U);
                ++combos;
            }
        }
    }
    CHECK(combos == 4U * 7U * 256U);
}

TEST_CASE("mpu6050: slow sampling gives NoNewData ticks and no stall")
{
    Config config;
    config.sample_rate_div = 255; // 256 ms at 1 kHz
    SimFixture f(config, 10'000);
    unsigned none = 0, fresh = 0;
    while (f.now < 30'000'000) {
        const auto outcome = f.tick();
        none += outcome.kind == Kind::NoNewData;
        fresh += outcome.kind == Kind::Fresh;
        REQUIRE(outcome.kind != Kind::NotReady);
    }
    CHECK(fresh >= 100U);
    CHECK(none > 20U * fresh);
    CHECK(reinits() == 0U);
}

TEST_CASE("mpu6050: a stall latches Stalled, reinitializes and recovers")
{
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.stall_data_ready = true;
    REQUIRE(f.until(Kind::NotReady));
    CHECK(f.model->stalled());
    CHECK(reinits() == 1U);
    CHECK(f.model->phase() == Mpu6050::Phase::Reset);
    f.device.stall_data_ready = false;
    const auto resets = f.device.resets();
    const int64_t reinit_at = f.now;
    REQUIRE(f.until(Kind::Fresh));
    CHECK(f.device.resets() == resets + 1U);
    CHECK(f.device.early() == 0U);                 // the 100 ms wait
    CHECK(f.now - reinit_at >= 150'000);           // reset 100 ms + settle 50 ms
    CHECK(f.device.reg(0x38) == kIntDataReady);    // re-enabled (imu_i2c/D-38)
    CHECK_FALSE(f.model->stalled());
    CHECK(reinits() == 1U);
}

TEST_CASE("mpu6050: three consecutive failed transfers start a reinit, two don't")
{
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.failNext(2, fake_bus_master::kAborted);
    CHECK(f.tick().kind == Kind::Failed);
    CHECK(f.tick().kind == Kind::Failed);
    CHECK(f.model->phase() == Mpu6050::Phase::Sampling);
    REQUIRE(f.until(Kind::Fresh));
    CHECK(reinits() == 0U);

    f.device.failNext(3, fake_bus_master::kTimeout);
    CHECK(f.tick().kind == Kind::Failed);
    CHECK(f.tick().kind == Kind::Failed);
    CHECK(f.tick().kind == Kind::Failed);
    CHECK(f.model->phase() == Mpu6050::Phase::Reset);
    CHECK(reinits() == 1U);
    REQUIRE(f.until(Kind::Fresh));
    CHECK(reinits() == 1U);
}

TEST_CASE("mpu6050: a runtime readback mismatch on either turn reinitializes")
{
    for (const uint8_t reg : {uint8_t{0x1A}, uint8_t{0x6B}}) {
        CAPTURE(reg);
        SimFixture f;
        REQUIRE(f.until(Kind::Fresh));
        // A changed register that keeps samples coming: only the readback sees it.
        f.device.corrupt(reg, reg == 0x6B ? 0x00 : 0x02);
        bool reinit = false;
        while (f.now < 5'000'000 && !reinit) {
            f.tick();
            reinit = f.model->phase() != Mpu6050::Phase::Sampling;
        }
        CHECK(reinit);
        CHECK(reinits() == 1U);
        CHECK_FALSE(f.model->stalled());
        REQUIRE(f.until(Kind::Fresh));
        CHECK(f.device.reg(reg) == (reg == 0x6B ? kPwrWakePllX : 0x03));
    }
}

TEST_CASE("mpu6050: a spontaneous reset is caught by the stall and recovers")
{
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.spontaneousReset();
    REQUIRE(f.until(Kind::NotReady));
    CHECK(f.model->stalled());
    CHECK(reinits() == 1U);
    REQUIRE(f.until(Kind::Fresh));
    CHECK_FALSE(f.device.asleep());
    CHECK_FALSE(f.model->stalled());
}

TEST_CASE("mpu6050: a failed reinit retries after 1 s and counts each attempt; unplug and replug recover")
{
    SimFixture f;
    REQUIRE(f.until(Kind::Fresh));
    f.device.unplug();
    // ReadFailed: the three failed reads, then the first attempt's reset fails.
    for (int i = 0; i < 3; ++i) { CHECK(f.tick().kind == Kind::Failed); }
    CHECK(reinits() == 1U);
    CHECK(f.tick().kind == Kind::Failed); // the reset write
    CHECK(f.model->phase() == Mpu6050::Phase::RetryWait);
    const int64_t failed_at = f.now;
    std::vector<int64_t> attempts;
    while (f.now - failed_at < 5'000'000) {
        const auto before = reinits();
        const auto outcome = f.tick();
        if (reinits() != before) {
            attempts.push_back(f.now);
            CHECK(outcome.kind == Kind::Failed);
        } else {
            CHECK(outcome.kind == Kind::NotReady);
        }
    }
    REQUIRE(attempts.size() >= 4U);
    CHECK(attempts[0] - failed_at >= kRetryUs);
    for (size_t i = 1; i < attempts.size(); ++i) {
        CHECK(attempts[i] - attempts[i - 1] >= kRetryUs);
    }
    CHECK(reinits() == 1U + attempts.size());

    f.device.replug();
    REQUIRE(f.until(Kind::Fresh, 3'000'000));
    CHECK(f.model->phase() == Mpu6050::Phase::Sampling);
    CHECK(f.device.reg(0x6B) == kPwrWakePllX);
}
