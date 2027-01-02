#include "doctest.h"
#include "fake_bus_master.hpp"
#include "fake_imu_bus.hpp"
#include "imu_test_support.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_i2c/bno055/driver.hpp"
#include "mod_imu_i2c/bno055/model.hpp"
#include "mod_imu_i2c/modules.hpp"
#include "mod_mock/modules.hpp"
#include "core/config_blob.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_task.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_kv.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_fusion_mock.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include <charconv>
#include <algorithm>
#include <bit>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <chrono>
#include <initializer_list>

namespace {
using namespace mod_imu_i2c::bno055;
namespace defs = drivelink::protocol::defs;
struct Manual : module_test::Manual {
    Manual() : module_test::Manual(fake_imu_bus::reset) {}
};
struct DriverFixture {
    Manual manual;
    fake_imu_bus::Device &device = fake_imu_bus::devices[0];
    Driver driver{device};
};
struct Fixture {
    Manual manual;
    core_os::KvStore store;
    const std::array<const core::ModuleType *, 4> types{
        mod_mock::kTypes[2], &mod_imu_i2c::kType, &mod_bus::kI2cType, &mod_aux_link::kAuxLinkType};
    std::unique_ptr<core::Core> c;
    static constexpr uint8_t type = defs::imu_i2c::kTypeId;
    explicit Fixture(std::vector<core::ParamPair> extra = {}, uint8_t sys_error = 0, bool aux = false,
                     bool legacy = false) {
        namespace bus = defs::bus_i2c;
        namespace imu = defs::imu_i2c;
        namespace link = defs::link_aux;
        namespace fusion = defs::fusion_mock;
        std::vector<core::persist::StoredInstance> layout(2);
        layout[0] = {5,1,255,"sensor",{{1,100},{2,0}}};
        layout[1] = {type,0,1,"imu",std::move(extra)};
        if (!legacy) {
            layout[1].pairs.push_back({imu::kBus, defs::wiringRef(bus::kTypeId, 0)});
            layout.push_back({bus::kTypeId,0,1,"bus",{{bus::kUnit,0},{bus::kSda,8},{bus::kScl,9}}});
        }
        if (aux) {
            layout.push_back({link::kTypeId,0,1,"aux",{{link::kBus,defs::wiringRef(bus::kTypeId,0)},{link::kNodeId,0x08}}});
            layout.push_back({fusion::kTypeId,0,1,"consumer",{{fusion::kImu,defs::sourceRef(imu::kTypeId,0,imu::kYaw)}}});
        }
        REQUIRE(core::persist::saveConfig(store,1,layout,{}).ok());
        fake_imu_bus::devices[0].regs[0x3A] = sys_error;
        if (sys_error) { fake_imu_bus::devices[0].regs[0x39] = 1; }
        reboot();
    }
    void reboot() {
        c.reset();
        c = std::make_unique<core::Core>(core::CoreConfig{});
        module_test::boot(*c, store, types); REQUIRE(c->start().ok());
    }
    void tick() { c->loop(1).runTick(1); }
    bool releasedAddress(uint8_t address) {
        using namespace fake_bus_master;
        const auto last = std::find_if(i2c.calls.rbegin(), i2c.calls.rend(),
                                       [&](const I2cCall &call) { return call.address == address; });
        return last != i2c.calls.rend() && last->operation == I2cOperation::Remove;
    }
    uint32_t get(uint16_t id) {
        core::Ref ref{type,0,id}; uint32_t value=0;
        REQUIRE(c->params().get({&ref,1},{&value,1}).ok()); return value;
    }
    uint32_t signal(uint16_t id) {
        auto *r=c->findRecord(type,0); auto i=r->itemIndex(id);
        REQUIRE(r->object != nullptr); REQUIRE(i!=core::detail::kNoItem);
        return core::loadValue(r->desc->items[i].type,r->bindings[i].ptr);
    }
    // Repeats `fn` while it is Withdrawn. A REVERT sets its params in several batches, so a
    // later one can be withdrawn after an earlier one was applied: it then sets the same
    // saved values again.
    template <typename Fn> core::Status configure(Fn fn) {
        return module_test::retryWithdrawn([&] { return imu_test::whileTicking(fn, [&] { tick(); }); });
    }
    core::Status action(uint16_t id, core::ActionOut &out, std::span<const uint8_t> blob={}, uint32_t value=0) {
        core::ActionArgs in; in.blob=blob; in.values[0]=value;
        return configure([&] { return c->runAction({type,0,id},in,out); });
    }
};
std::array<uint8_t,kCalibrationBlobBytes> blob(int value=123) {
    Calibration cal; cal.valid=true; cal.has_sic=true; cal.values.fill(value);
    std::array<uint8_t,kCalibrationBlobBytes> bytes{}; REQUIRE(encodeCalibration(cal,bytes)); return bytes;
}
}

TEST_CASE("IMU blob exact validation and atomic decoding") {
    auto bytes=blob(); Calibration cal; cal.values[0]=77;
    CHECK(decodeCalibration(bytes,cal)); CHECK(cal.valid); CHECK(cal.has_sic); CHECK(cal.values[19]==123);
    const auto saved=cal.values;
    for (size_t n=0;n<bytes.size();++n) { CHECK_FALSE(decodeCalibration({bytes.data(),n},cal)); CHECK(cal.values==saved); }
    bytes[0]=2; CHECK_FALSE(decodeCalibration(bytes,cal)); bytes[0]=1;
    bytes[1]=2; CHECK_FALSE(decodeCalibration(bytes,cal)); bytes[1]=0;
    bytes[8]=255; bytes[9]=255; CHECK_FALSE(decodeCalibration(bytes,cal)); // negative radius
}

TEST_CASE("IMU fake bus identity timing sample scales and complete publication") {
    DriverFixture f; REQUIRE(f.driver.init()==0); CHECK(f.device.regs[0x3B]==6);
    REQUIRE(f.driver.setMode(12)==0);
    fake_imu_bus::put16(f.device,0x08,-100); fake_imu_bus::put16(f.device,0x0E,160);
    fake_imu_bus::put16(f.device,0x14,-900); fake_imu_bus::put16(f.device,0x1A,900);
    fake_imu_bus::put16(f.device,0x1C,-1800); fake_imu_bus::put16(f.device,0x1E,450);
    fake_imu_bus::put16(f.device,0x20,16384); fake_imu_bus::put16(f.device,0x22,-8192);
    fake_imu_bus::put16(f.device,0x28,200); fake_imu_bus::put16(f.device,0x2E,981);
    f.device.regs[0x34]=251; f.device.regs[0x35]=0b11100100;
    Sample s; REQUIRE(f.driver.readSample(s)==0);
    CHECK(s.accel[0]==doctest::Approx(-1)); CHECK(s.mag[0]==doctest::Approx(10));
    CHECK(s.gyro[0]==doctest::Approx(-1)); CHECK(s.yaw==doctest::Approx(1));
    CHECK(s.roll==doctest::Approx(-2)); CHECK(s.pitch==doctest::Approx(.5));
    CHECK(s.quaternion[0]==doctest::Approx(1)); CHECK(s.quaternion[1]==doctest::Approx(-.5));
    CHECK(s.linear_accel[0]==doctest::Approx(2)); CHECK(s.gravity[0]==doctest::Approx(9.81));
    CHECK(s.temperature==-5); CHECK(s.calibration==std::array<uint8_t,4>{3,2,1,0});
    f.device.fail_read_reg=0x08; CHECK(f.driver.readSample(s)==f.device.error); CHECK(s.yaw==doctest::Approx(1));
    f.device.fail_read_reg=-1;
    for (uint8_t m=0;m<=12;++m) { REQUIRE(f.driver.setMode(m)==0); CHECK(f.driver.mode()==m); CHECK((modeAvailability(m)!=0)==(m!=0)); }
    CHECK(f.device.bad_timing==0); CHECK(f.driver.setMode(13)!=0);
    CHECK((modeAvailability(2)&128)==0); CHECK((modeAvailability(3)&128)==0); CHECK((modeAvailability(12)&128)!=0);
    CHECK(f.device.trace[0].at_ms==400);
}

TEST_CASE("IMU bounded missing sensor wrong identity NACK and page errors") {
    DriverFixture f;
    SUBCASE("timeout") { f.device.fail_read_reg=0; }
    SUBCASE("wrong identity") { f.device.regs[0]=0; }
    SUBCASE("page NACK") { f.device.fail_write_reg=7; }
    CHECK(f.driver.init()!=0); CHECK(f.device.transfers<=14); CHECK(f.device.now_ms<=700);
}

TEST_CASE("IMU calibration register order restore errors and independent devices") {
    DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    Calibration cal; REQUIRE(decodeCalibration(blob(),cal));
    cal.values[0]=-123; cal.values[7]=234; cal.values[4]=-345; cal.values[3]=456;
    REQUIRE(f.driver.applyCalibration(cal)==0); CHECK(f.driver.mode()==12);
    CHECK(f.device.regs[0x55]==static_cast<uint8_t>(-123)); CHECK(f.device.regs[0x5B]==static_cast<uint8_t>(234));
    Calibration read; REQUIRE(f.driver.readCalibration(read)==0); CHECK(read.values==cal.values); CHECK(read.has_sic);
    f.device.fail_read_reg=0x43; read.values[0]=999;
    CHECK(f.driver.readCalibration(read)==f.device.error); CHECK(read.values[0]==999); CHECK(f.driver.mode()==12);
    f.device.fail_read_reg=-1; f.device.fail_write_reg=0x55;
    CHECK(f.driver.applyCalibration(cal)==f.device.error); CHECK(f.driver.mode()==12); CHECK(f.device.bad_timing==0);
    Driver second(fake_imu_bus::devices[1]);
    REQUIRE(second.init()==0); REQUIRE(second.setMode(8)==0); CHECK(f.driver.mode()==12);
}

TEST_CASE("IMU calibration actions persist through SAVE and reboot and reject malformed data") {
    Fixture f; core::ActionOut out;
    CHECK_FALSE(f.action(kCalibrationApply,out).ok());
    auto bytes=blob(); REQUIRE(f.action(kCalibrationWrite,out,bytes).ok());
    CHECK(f.get(64)==1); CHECK(f.get(66)==123); CHECK(f.c->params().nvsDirty());
    bytes[0]=2; CHECK_FALSE(f.action(kCalibrationWrite,out,bytes).ok()); CHECK(f.get(66)==123);
    REQUIRE(f.c->save().ok()); CHECK_FALSE(f.c->params().nvsDirty());
    f.reboot(); CHECK(f.get(66)==123); REQUIRE(f.action(kCalibrationRead,out).ok());
    Calibration read; REQUIRE(decodeCalibration({out.blob.data(),out.blob_size},read)); CHECK(read.values[0]==123);
    bytes=blob(321); REQUIRE(f.action(kCalibrationWrite,out,bytes).ok());
    REQUIRE(f.action(kCalibrationApply,out).ok()); REQUIRE(f.action(kCalibrationRead,out).ok());
    REQUIRE(decodeCalibration({out.blob.data(),out.blob_size},read)); CHECK(read.values[0]==321);
    REQUIRE(f.c->save().ok());
    REQUIRE(f.c->setLabel(f.type,0,"renamed").ok()); // SAVE pending layout must retain live action writes
    bytes=blob(456); REQUIRE(f.action(kCalibrationWrite,out,bytes).ok()); REQUIRE(f.c->save().ok());
    f.reboot(); CHECK(f.get(66)==456);
}

TEST_CASE("IMU real module stale values recovery and restore failure") {
    Fixture f; REQUIRE(f.c->instancesFailed()==0); f.tick(); CHECK(f.signal(283)==1); CHECK(f.signal(285)>0);
    auto &device=fake_imu_bus::devices[0]; device.fail_read_reg=8; const auto count=f.signal(285);
    f.tick(); CHECK(f.signal(283)==0); CHECK(f.signal(285)==count); CHECK(f.signal(284)!=UINT32_MAX);
    device.fail_read_reg=-1; f.tick(); CHECK(f.signal(283)==1); CHECK(f.signal(285)==count+1);
    core::ActionOut out; auto bytes=blob(); REQUIRE(f.action(kCalibrationWrite,out,bytes).ok()); REQUIRE(f.c->save().ok());
    f.reboot(); CHECK(f.c->instancesFailed()==0); CHECK(f.get(66)==123); CHECK(device.regs[0x55]==123);
    device.fail_write_reg=0x55; f.reboot(); CHECK(f.c->instancesFailed()==1); CHECK(f.releasedAddress(0x28));
    CHECK(f.c->arm().detail==core::Detail::StartFailed);
}

TEST_CASE("BNO055 measurement divisors apply per axis and persist through SAVE and REVERT") {
    namespace d = defs::imu_i2c;
    Fixture f;
    REQUIRE(f.c->instancesFailed() == 0);
    auto &device = fake_imu_bus::devices[0];
    struct Axis { uint16_t param, signal; uint8_t reg; int16_t counts; };
    constexpr Axis axes[]{
        {d::kCalibrationGyroScaleX, d::kGyroX, 0x14, 900},
        {d::kCalibrationGyroScaleY, d::kGyroY, 0x16, 900},
        {d::kCalibrationGyroScaleZ, d::kGyroZ, 0x18, 900},
        {d::kCalibrationAccelScaleX, d::kAccelX, 0x08, 100},
        {d::kCalibrationAccelScaleY, d::kAccelY, 0x0A, 100},
        {d::kCalibrationAccelScaleZ, d::kAccelZ, 0x0C, 100},
        {d::kCalibrationLinearAccelScaleX, d::kLinearAccelX, 0x28, 100},
        {d::kCalibrationLinearAccelScaleY, d::kLinearAccelY, 0x2A, 100},
        {d::kCalibrationLinearAccelScaleZ, d::kLinearAccelZ, 0x2C, 100},
        {d::kCalibrationGravityScaleX, d::kGravityX, 0x2E, 100},
        {d::kCalibrationGravityScaleY, d::kGravityY, 0x30, 100},
        {d::kCalibrationGravityScaleZ, d::kGravityZ, 0x32, 100},
        {d::kCalibrationMagScaleX, d::kMagX, 0x0E, 16},
        {d::kCalibrationMagScaleY, d::kMagY, 0x10, 16},
        {d::kCalibrationMagScaleZ, d::kMagZ, 0x12, 16},
    };
    std::array<core::SetEntry, std::size(axes) + 1> updates{};
    std::array<uint32_t, updates.size()> applied{};
    for (size_t i = 0; i < std::size(axes); ++i) {
        const auto &axis = axes[i];
        fake_imu_bus::put16(device, axis.reg, -axis.counts);
        CHECK(defs::f32FromBits(f.get(axis.param)) == 1.F);
        const float divisor = 1.F + static_cast<float>(i + 1) / 4.F;
        updates[i] = {{f.type, 0, axis.param}, std::bit_cast<uint32_t>(divisor)};
    }
    device.regs[0x34] = 251; // -5 °C
    fake_imu_bus::put16(device, 0x1A, 900);
    fake_imu_bus::put16(device, 0x20, 16384);
    updates.back() = {{f.type, 0, d::kCalibrationTemperatureScale}, std::bit_cast<uint32_t>(2.F)};
    f.tick();
    for (const auto &axis : axes) { CHECK(defs::f32FromBits(f.signal(axis.signal)) == -1.F); }
    CHECK(std::bit_cast<int32_t>(f.signal(d::kTemperature)) == -5);

    core::PendingSet pending;
    REQUIRE(f.c->params().stage(updates, applied, pending).ok());
    f.tick();
    REQUIRE(f.c->params().complete(pending, 0).ok());
    CHECK(f.c->params().nvsDirty());
    for (size_t i = 0; i < std::size(axes); ++i) {
        CHECK(defs::f32FromBits(f.signal(axes[i].signal)) ==
              doctest::Approx(-1.F / defs::f32FromBits(applied[i])));
    }
    CHECK(std::bit_cast<int32_t>(f.signal(d::kTemperature)) == -3);
    CHECK(defs::f32FromBits(f.signal(d::kYaw)) == 1.F);
    CHECK(defs::f32FromBits(f.signal(d::kQuaternionW)) == 1.F);
    REQUIRE(f.c->save().ok());
    f.reboot();
    f.tick();
    CHECK(f.get(d::kCalibrationGyroScaleZ) == updates[2].bits);
    CHECK(defs::f32FromBits(f.signal(d::kGyroZ)) == doctest::Approx(-1.F / 1.75F));
    CHECK(std::bit_cast<int32_t>(f.signal(d::kTemperature)) == -3);

    auto gyro_z = updates[2];
    gyro_z.bits = std::bit_cast<uint32_t>(std::numeric_limits<float>::infinity());
    CHECK(f.c->params().stage({&gyro_z, 1}, applied, pending).detail == core::Detail::NonFiniteFloat);
    CHECK(f.get(d::kCalibrationGyroScaleZ) == updates[2].bits);
    gyro_z.bits = 0;
    REQUIRE(f.c->params().stage({&gyro_z, 1}, applied, pending).ok());
    f.tick();
    REQUIRE(f.c->params().complete(pending, 0).ok());
    CHECK(defs::f32FromBits(f.get(d::kCalibrationGyroScaleZ)) == 0.1F);
    CHECK(defs::f32FromBits(f.signal(d::kGyroZ)) == -10.F);
    REQUIRE(f.configure([&] { return f.c->revert(); }).ok());
    f.tick();
    CHECK(defs::f32FromBits(f.signal(d::kGyroZ)) == doctest::Approx(-1.F / 1.75F));
}

TEST_CASE("IMU paused parameter updates validate all entries before mutation") {
    Fixture f; auto &r=*f.c->findRecord(f.type,0); auto &slot=f.c->loop(1).actionSlot();
    std::array<core::ActionParamUpdate,2> updates{{{66,10},{67,20}}};
    CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0);
    slot.target=r.object.get(); slot.state.store(core::ActionState::Paused);
    SUBCASE("success updates bindings shadows and dirty together") {
        REQUIRE(f.c->params().applyPaused(r,updates).ok());
        CHECK(f.get(66)==10); CHECK(f.get(67)==20);
        CHECK(core::loadValue(defs::ValueType::I32,r.bindings[r.itemIndex(66)].ptr)==10);
        CHECK(f.c->params().nvsDirty());
    }
    SUBCASE("unknown id") { updates[1].id=65535; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("range rejection is not clamping") { updates[1].bits=32768; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("duplicate") { updates[1].id=66; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("structural") { updates[1]={6,8}; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("signal") { updates[1]={256,0}; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("hook remains loop-only") {
        auto &b=r.bindings[r.itemIndex(67)]; b.hook=[](void *,uint16_t) {};
        CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); b.hook=nullptr;
    }
    SUBCASE("wrong instance ownership") { slot.target=nullptr; CHECK_FALSE(f.c->params().applyPaused(r,updates).ok()); CHECK(f.get(66)==0); }
    SUBCASE("bounded update count") {
        std::array<core::ActionParamUpdate,25> too_many{};
        CHECK_FALSE(f.c->params().applyPaused(r,too_many).ok()); CHECK(f.get(66)==0);
    }
    slot.state.store(core::ActionState::Empty);
}

TEST_CASE("IMU calibration torn and failed SAVE retains a complete generation") {
    Fixture f; core::ActionOut out; auto first=blob(123), next=blob(234);
    REQUIRE(f.action(kCalibrationWrite,out,first).ok()); REQUIRE(f.c->save().ok());
    REQUIRE(f.action(kCalibrationWrite,out,next).ok());
    SUBCASE("power loss before layout commit") {
        core_os::native::failWritesAfter(f.store,2);
        CHECK_FALSE(f.c->save().ok()); CHECK(f.c->params().nvsDirty());
    }
    SUBCASE("torn calibration blob") { core_os::native::tearWriteAfter(f.store,1); REQUIRE(f.c->save().ok()); }
    SUBCASE("corrupt calibration blob") { core_os::native::tearWriteAfter(f.store,1,core_os::native::Tear::Corrupt); REQUIRE(f.c->save().ok()); }
    core_os::native::clearFaults(f.store); f.reboot(); CHECK(f.get(66)==123);
    REQUIRE(f.action(kCalibrationRead,out).ok()); Calibration read;
    REQUIRE(decodeCalibration({out.blob.data(),out.blob_size},read)); CHECK(read.values[0]==123);
    REQUIRE(f.action(kCalibrationWrite,out,next).ok()); REQUIRE(f.c->save().ok()); f.reboot(); CHECK(f.get(66)==234);
}

TEST_CASE("IMU REVERT restores staged calibration without applying it") {
    Fixture f; core::ActionOut out; auto first=blob(123), next=blob(234);
    REQUIRE(f.action(kCalibrationWrite,out,first).ok()); REQUIRE(f.action(kCalibrationApply,out).ok()); REQUIRE(f.c->save().ok());
    REQUIRE(f.action(kCalibrationWrite,out,next).ok()); REQUIRE(f.action(kCalibrationApply,out).ok());
    REQUIRE(f.configure([&] { return f.c->revert(); }).ok()); CHECK(f.get(66)==123);
    REQUIRE(f.action(kCalibrationRead,out).ok()); Calibration read;
    REQUIRE(decodeCalibration({out.blob.data(),out.blob_size},read)); CHECK(read.values[0]==234); // sensor still has 234
    REQUIRE(f.configure([&] { return f.c->revert(); }).ok());
    REQUIRE(f.action(kCalibrationApply,out).ok()); REQUIRE(f.action(kCalibrationRead,out).ok());
    REQUIRE(decodeCalibration({out.blob.data(),out.blob_size},read)); CHECK(read.values[0]==123);
}

TEST_CASE("IMU calibration is erased with removed instance and id reuse") {
    Fixture f; core::ActionOut out; auto bytes=blob();
    REQUIRE(f.action(kCalibrationWrite,out,bytes).ok()); REQUIRE(f.c->save().ok());
    REQUIRE(f.c->removeInstance(f.type,0).ok()); REQUIRE(f.c->save().ok()); f.reboot();
    uint8_t fresh=255;
    REQUIRE(f.c->addInstance(f.type,1,"fresh",fresh).ok()); CHECK(fresh==0);
    const core::SetEntry bus{{f.type,fresh,defs::imu_i2c::kBus},defs::wiringRef(defs::bus_i2c::kTypeId,0)}; uint32_t applied=0;
    REQUIRE(f.c->params().set({&bus,1},{&applied,1}).accepted()); REQUIRE(f.c->save().ok()); f.reboot();
    REQUIRE(f.c->instancesFailed()==0);
    CHECK(f.get(64)==0); CHECK(f.get(66)==0); CHECK_FALSE(f.action(kCalibrationApply,out).ok());
    REQUIRE(core::persist::eraseAll(f.store).ok()); f.reboot(); CHECK(f.c->instancesFailed()==0);
    CHECK(f.c->findRecord(f.type,0)==nullptr);
}

TEST_CASE("IMU mode write uncertainty can be recovered by explicit mode action") {
    DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    f.device.fail_write_reg=0x3D;
    CHECK(f.driver.setMode(8)==f.device.error); CHECK(f.driver.mode()==255);
    f.device.fail_write_reg=-1; REQUIRE(f.driver.setMode(8)==0); CHECK(f.driver.mode()==8);
    CHECK(f.device.bad_timing==0);
}

TEST_CASE("IMU warm startup restores page units axes and CONFIG timing") {
    DriverFixture f; f.device.regs[7]=1; f.device.regs[0x3D]=12;
    f.device.regs[0x3B]=128; f.device.regs[0x41]=0; f.device.regs[0x42]=7;
    f.device.regs[0x40]=1;
    REQUIRE(f.driver.init()==0);
    CHECK(f.device.regs[7]==0); CHECK(f.device.regs[0x3B]==6);
    CHECK(f.device.regs[0x41]==0x24); CHECK(f.device.regs[0x42]==0);
    CHECK(f.device.regs[0x40]==0);
    CHECK(f.driver.mode()==0); CHECK(f.device.bad_timing==0);
}

TEST_CASE("IMU calibration SIC and mode restoration errors leave output unchanged") {
    DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    Calibration cal; REQUIRE(decodeCalibration(blob(),cal));
    f.device.fail_write_reg=0x43;
    CHECK(f.driver.applyCalibration(cal)==f.device.error); CHECK(f.driver.mode()==12);
    f.device.fail_write_reg=-1;
    // Enter CONFIG, verify health, offsets, SIC, then restore-mode write.
    f.device.fail_transfer=f.device.transfers+5;
    cal.values[0]=999;
    CHECK(f.driver.readCalibration(cal)==f.device.error); CHECK(cal.values[0]==999);
    CHECK(f.driver.mode()==255);
    f.device.fail_transfer=0; REQUIRE(f.driver.setMode(12)==0);
    REQUIRE(f.driver.readCalibration(cal)==0); CHECK(cal.values[0]==123);
}

TEST_CASE("IMU readable but unhealthy sensor never publishes a fresh sample") {
    DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    Sample sample; sample.yaw=123;
    SUBCASE("internal error") { f.device.regs[0x39]=1; f.device.regs[0x3A]=7; }
    SUBCASE("still initializing") { f.device.regs[0x39]=3; }
    SUBCASE("sensor-only reset") { f.device.regs[0x39]=0; f.device.regs[0x3D]=0; f.device.regs[0x3B]=128; }
    SUBCASE("units changed") { f.device.regs[0x3B]=128; }
    SUBCASE("unexpected operating mode") { f.device.regs[0x3D]=8; }
    CHECK(f.driver.readSample(sample)!=0); CHECK(sample.yaw==123);
}

TEST_CASE("IMU ignores a stale SYS_ERR unless SYS_STATUS reports a system error") {
    // A real BNO055 kept SYS_ERR 0x09 while running fusion (SYS_STATUS 5).
    DriverFixture f; f.device.regs[0x3A]=9;
    REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    Sample sample; CHECK(f.driver.readSample(sample)==0);
    f.device.regs[0x39]=1;
    CHECK(f.driver.readSample(sample)!=0);
}

TEST_CASE("IMU ignores reserved OPR_MODE bits") {
    // A real BNO055 read OPR_MODE 0x10 in CONFIG.
    DriverFixture f; f.device.regs[0x3D]=0x10;
    REQUIRE(f.driver.init()==0); CHECK(f.driver.mode()==0);
    REQUIRE(f.driver.setMode(12)==0);
    f.device.regs[0x3D]|=0x10;
    Sample sample; CHECK(f.driver.readSample(sample)==0); CHECK(f.driver.mode()==12);
}

TEST_CASE("IMU initialization health errors gate ARM and readiness waits are bounded") {
    SUBCASE("core start failure") {
        Fixture f({},7); CHECK(f.c->instancesFailed()==1);
        CHECK(f.c->arm().detail==core::Detail::StartFailed); CHECK(f.releasedAddress(0x28));
    }
    SUBCASE("initializing status cannot wait indefinitely") {
        DriverFixture f; f.device.regs[0x39]=3;
        CHECK(f.driver.init()!=0); CHECK(f.device.now_ms==900); CHECK(f.device.transfers<60);
    }
}

TEST_CASE("IMU saved before the shared bus can be repaired in place") {
    namespace imu = defs::imu_i2c;
    namespace bus = defs::bus_i2c;
    Fixture f({{1, 8}, {2, 9}, {4, 400'000}, {5, 10}, {7, 0}, {imu::kAddress, 0x29},
                     {imu::kStartupMode, 8}, {imu::kCalibrationValid, 1}, {imu::kCalibrationAccelX, 123}},
              0, false, true);
    CHECK(f.c->instancesFailed() == 1);
    CHECK(f.c->arm().detail == core::Detail::StartFailed);
    CHECK(f.get(imu::kBus) == defs::kUnwired);
    CHECK(f.get(imu::kCalibrationAccelX) == 123);
    uint8_t instance = 0;
    REQUIRE(f.c->addInstance(bus::kTypeId, 1, "bus", instance).ok());
    const core::SetEntry config[]{
        {{bus::kTypeId, instance, bus::kUnit}, 0},
        {{bus::kTypeId, instance, bus::kSda}, 8},
        {{bus::kTypeId, instance, bus::kScl}, 9},
        {{imu::kTypeId, 0, imu::kBus}, defs::wiringRef(bus::kTypeId, instance)},
    };
    std::array<uint32_t, std::size(config)> applied{};
    REQUIRE(f.c->params().set(config, applied).accepted());
    REQUIRE(f.c->save().ok());
    f.reboot();
    REQUIRE(f.c->instancesFailed() == 0);
    f.tick();
    CHECK(f.signal(imu::kValid) == 1);
    CHECK(f.signal(imu::kActualMode) == 8);
    CHECK(f.get(imu::kAddress) == 0x29);
    CHECK(f.get(imu::kCalibrationAccelX) == 123);
    CHECK(fake_imu_bus::devices[1].regs[0x55] == 123);
}

TEST_CASE("a BNO055 that v0.3.2 saved fails until it gets a bus, and keeps its settings") {
    // The instance blob of `imu.bno055` from the flash of the released v0.3.2 in QEMU, with SDA 8 and SCL 9 (distribution/D-42).
    constexpr std::string_view kSaved =
        "01020000002d000100080000000200090000000300280000000400801a060005000a00000006000c00000007000000000040"
        "0000000000410000000000420000000000430000000000440000000000450000000000460000000000470000000000480000"
        "0000004900000000004a00000000004b00000000004c00000000004d00000000004e00000000004f00000000005000000000"
        "0051000000000052000000000053000000000054000000000055000000000056000000803f57000000803f58000000803f59"
        "000000803f5a000000803f5b000000803f5c000000803f5d000000803f5e000000803f5f000000803f60000000803f610000"
        "00803f62000000803f63000000803f64000000803f65000000803fa52f1949";
    std::vector<uint8_t> bytes(kSaved.size() / 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto digits = kSaved.substr(2 * i, 2);
        std::from_chars(digits.data(), digits.data() + digits.size(), bytes[i], 16);
    }
    uint32_t generation = 0;
    std::vector<core::ParamPair> saved;
    REQUIRE(core::decodeInstanceBlob(bytes, generation, saved));
    REQUIRE(saved.size() == 45);
    Fixture f(saved, 0, false, true);
    // What the host looks at after an update: one failed, and one fewer running than the two before.
    REQUIRE(f.c->findRecord(Fixture::type, 0) != nullptr);
    CHECK(f.c->findRecord(Fixture::type, 0)->state == core::InstanceState::Failed);
    CHECK(f.c->instanceCount() == 1);
    CHECK_FALSE(f.c->layoutInvalid());
    CHECK(f.c->configLoadedFromNvs());
    CHECK(f.get(defs::imu_i2c::kAddress) == 0x28);
    CHECK(f.get(defs::imu_i2c::kStartupMode) == 12);
}

TEST_CASE("BNO055 startup services a stuck I2C bus before the first tick") {
    using namespace fake_bus_master;
    using enum I2cOperation;
    namespace imu = defs::imu_i2c;
    Fixture f({}, 0, true);
    i2c.calls.clear();
    i2c.low_lines = bus_master::kSdaLow;

    SUBCASE("the transient hold releases during the probe retries") {
        i2c.sleep = [](uint32_t ms) {
            for (auto &device : fake_imu_bus::devices) { device.delayMs(ms); }
            if (ms == 50) { i2c.low_lines = 0; }
        };
        f.reboot();
        REQUIRE(f.c->instancesFailed() == 0);
        CHECK(std::ranges::count(i2c.calls, I2cCall{Clear}) == 1);
        CHECK(std::ranges::count(i2c.calls, I2cCall{Open}) == 2);
        f.tick();
        CHECK(f.signal(imu::kValid) == 1);
    }
    SUBCASE("a persistent hold still fails startup and releases the address") {
        i2c.clear_result = {kTimeout, bus_master::kSdaLow};
        f.reboot();
        CHECK(f.c->instancesFailed() == 1);
        CHECK(f.releasedAddress(0x28));
        CHECK(std::ranges::count(i2c.calls, I2cCall{Clear}) == 1);
        CHECK(std::ranges::count(i2c.calls, I2cCall{Open}) == 1);
    }
}

TEST_CASE("BNO055 samples reach consumers in the same tick and paused actions respect the aux loop") {
    namespace fusion = defs::fusion_mock;
    Fixture f({}, 0, true);
    REQUIRE(f.c->instancesFailed() == 0);
    CHECK(f.c->loop(1).refusesPauseWhileArmed());
    fake_imu_bus::put16(fake_imu_bus::devices[0], 0x1A, 900);
    f.tick();
    const auto *consumer = f.c->findRecord(fusion::kTypeId, 0);
    REQUIRE(consumer != nullptr);
    const auto combined = consumer->itemIndex(fusion::kCombined);
    REQUIRE(combined != core::detail::kNoItem);
    CHECK(core::loadValue(defs::ValueType::F32, consumer->bindings[combined].ptr) == std::bit_cast<uint32_t>(1.0F));

    const uint16_t actions[]{kCalibrationWrite, kCalibrationRead, kCalibrationApply, kSetMode};
    const auto bytes = blob();
    core::ActionArgs args;
    args.blob = bytes;
    args.values[0] = 12;
    core::ActionOut out;
    const auto transfers = fake_bus_master::i2c.writes.size();
    f.c->params().setArmed(true);
    for (const uint16_t id : actions) {
        const auto refused = f.c->runAction({f.type, 0, id}, args, out);
        CHECK(refused.result == core::Result::Armed);
        CHECK(refused.detail == core::Detail::LockedWhileArmed);
    }
    CHECK(fake_bus_master::i2c.writes.size() == transfers);
    f.c->params().setArmed(false);
    REQUIRE(f.action(kCalibrationWrite, out, bytes).ok());
    REQUIRE(f.action(kCalibrationApply, out).ok());
    REQUIRE(f.action(kCalibrationRead, out).ok());
    CHECK(f.action(kSetMode, out, {}, 12).ok());
}

TEST_CASE("BNO055: calibrate_gyro_bias answers WrongModel with no bus transfer") {
    constexpr uint16_t kCalibrateGyroBias = defs::imu_i2c::kCalibrateGyroBias;
    core::ActionOut out;
    {
        Fixture f;
        const auto status = f.action(kCalibrateGyroBias, out);
        CHECK(status.result == core::Result::InvalidArgument);
        CHECK(status.detail == core::Detail::WrongModel);
    }

    // On the model itself: no transfer at all.
    fake_imu_bus::Device device;
    mod_imu_i2c::State state;
    mod_imu_i2c::bno055::Bno055 model(0, device, state);
    const auto before = device.transfers;
    const core::ActionArgs in;
    CHECK(model.runAction(kCalibrateGyroBias, in, out).detail == core::Detail::WrongModel);
    CHECK(model.runAction(775, in, out).detail == core::Detail::UnknownRef);
    CHECK(device.transfers == before);
}

TEST_CASE("IMU reset and internal errors retain sample count and recover on healthy data") {
    Fixture f; f.tick(); const auto count=f.signal(285);
    auto &d=fake_imu_bus::devices[0]; d.regs[0x39]=1; d.regs[0x3A]=7;
    f.tick(); CHECK(f.signal(283)==0); CHECK(f.signal(285)==count);
    d.regs[0x39]=5; d.regs[0x3A]=0;
    f.tick(); CHECK(f.signal(283)==1); CHECK(f.signal(285)==count+1);
    d.regs[0x39]=0; d.regs[0x3D]=0; d.regs[0x3B]=128;
    f.tick(); CHECK(f.signal(283)==0); CHECK(f.signal(287)==0); CHECK(f.signal(285)==count+1);
    f.tick(); CHECK(f.signal(283)==0); CHECK(f.signal(285)==count+1);
}

TEST_CASE("IMU unit validation checks all defined bits and ignores reserved ones") {
    for (uint8_t bit : std::initializer_list<uint8_t>{0,1,2,4,7}) {
        DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
        f.device.regs[0x3B] ^= uint8_t{1} << bit;
        Sample sample; sample.temperature=77;
        CHECK(f.driver.readSample(sample)!=0); CHECK(sample.temperature==77);
        CHECK(f.driver.setMode(12)!=0); // also rejected before a mode action succeeds
    }
    DriverFixture f; REQUIRE(f.driver.init()==0); REQUIRE(f.driver.setMode(12)==0);
    f.device.regs[0x3B] |= 0x68; // reserved bits 3,5,6
    Sample sample; CHECK(f.driver.readSample(sample)==0); CHECK(f.driver.setMode(12)==0);
}
