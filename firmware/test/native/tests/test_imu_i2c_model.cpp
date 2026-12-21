// imu.i2c's model setting and its address check (imu_i2c I2, imu_i2c/D-3, imu_i2c/D-27, imu_i2c/D-28).
#include "doctest.h"
#include "fake_bus_master.hpp"
#include "fake_imu_bus.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/modules.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_kv.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <vector>

namespace {
namespace defs = drivelink::protocol::defs;
namespace imu = defs::imu_i2c;
namespace bus = defs::bus_i2c;
namespace codes = defs::diag::codes::imu_i2c;

// Manual scheduling for the fixture's lifetime, the core included.
struct ManualScheduling {
    ManualScheduling()
    {
        core_os::native::setManualScheduling(true);
        core_os::native::resetBootInfo();
        core_os::native::resetRecordedDiag();
        fake_imu_bus::reset();
        fake_bus_master::i2c.calls.clear();
    }
    ~ManualScheduling() { core_os::native::setManualScheduling(false); }
};

// A sensor loop with one bus.i2c and one imu.i2c at `address`, the model
// param left at its default.
struct ModelFixture {
    ManualScheduling manual;
    core_os::KvStore store;
    core::Core c{core::CoreConfig{}};

    explicit ModelFixture(uint8_t address)
    {
        const std::vector<core::persist::StoredInstance> layout{
            {5, 1, 255, "sensor", {{1, 100}, {2, 0}}}, // the sensor loop at 100 Hz, as in test_imu_modules.cpp
            {bus::kTypeId, 0, 1, "bus", {{bus::kUnit, 0}, {bus::kSda, 8}, {bus::kScl, 9}}},
            {imu::kTypeId, 0, 1, "imu", {{imu::kBus, defs::wiringRef(bus::kTypeId, 0)}, {imu::kAddress, address}}},
        };
        const std::array<const core::ModuleType *, 2> types{&mod_imu_i2c::kType, &mod_bus::kI2cType};
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        REQUIRE(c.init(types).ok());
        REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        REQUIRE(c.start().ok());
    }

    uint32_t param(uint16_t id)
    {
        core::Ref ref{imu::kTypeId, 0, id};
        uint32_t value = 0;
        REQUIRE(c.params().get({&ref, 1}, {&value, 1}).ok());
        return value;
    }
    bool touched(uint8_t address) const
    {
        return std::ranges::any_of(fake_bus_master::i2c.calls,
                                   [&](const fake_bus_master::I2cCall &call) { return call.address == address; });
    }
};

std::vector<core_os::native::RecordedReport> initFailed()
{
    std::vector<core_os::native::RecordedReport> out;
    for (const auto &r : core_os::native::recordedReports()) {
        if (r.code.source == codes::kInitFailed.source && r.code.code == codes::kInitFailed.code) {
            out.push_back(r);
        }
    }
    return out;
}
} // namespace

TEST_CASE("imu.i2c: model defaults to bno055 and the BNO055 starts at 0x28 and 0x29")
{
    const auto model = std::ranges::find(imu::kDesc.items, imu::kModel, &defs::ItemDesc::id);
    REQUIRE(model != imu::kDesc.items.end());
    CHECK(model->type == defs::ValueType::Enum);
    CHECK(defs::hasFlag(*model, defs::ItemFlag::RebootRequired));

    for (const uint8_t address : {0x28, 0x29}) {
        CAPTURE(address);
        ModelFixture f(address);
        CHECK(f.c.instancesFailed() == 0);
        CHECK(f.param(imu::kModel) == static_cast<uint32_t>(mod_imu_i2c::ModelId::Bno055));
        CHECK(initFailed().empty());
        CHECK(fake_imu_bus::devices[address - 0x28].transfers > 0);
    }
}

TEST_CASE("imu.i2c: an address the model doesn't accept fails stage 2 before any bus access")
{
    ModelFixture f(0x68);
    CHECK(f.c.instancesFailed() == 1);
    CHECK(f.c.arm().detail == core::Detail::StartFailed);
    const auto fails = initFailed();
    REQUIRE(fails.size() == 1U);
    CHECK(fails[0].arg0 == 2U);
    CHECK(fails[0].arg1 == 0x68U);
    CHECK_FALSE(f.touched(0x68)); // no attach, no remove
    CHECK(fake_imu_bus::devices[0].transfers == 0U);
    CHECK(fake_imu_bus::devices[1].transfers == 0U);
}

TEST_CASE("imu.i2c: the BNO055 model accepts only its two addresses")
{
    fake_imu_bus::reset();
    mod_imu_i2c::State state;
    std::unique_ptr<mod_imu_i2c::Model> model(
        mod_imu_i2c::makeModel(static_cast<uint8_t>(mod_imu_i2c::ModelId::Bno055), 0, fake_imu_bus::devices[0], state));
    REQUIRE(model);
    for (unsigned address = 0x08; address <= 0x77; ++address) {
        CAPTURE(address);
        CHECK(model->addressValid(static_cast<uint8_t>(address)) == (address == 0x28 || address == 0x29));
    }
    CHECK(model->sampleBytes() == 54U);
    CHECK(mod_imu_i2c::makeModel(1, 0, fake_imu_bus::devices[0], state) == nullptr);
}

TEST_CASE("imu.i2c: the retired param ids stay out of the descriptor")
{
    for (const uint16_t id : {1, 2, 4, 5, 7}) {
        CAPTURE(id);
        CHECK(std::ranges::find(imu::kDesc.items, id, &defs::ItemDesc::id) == imu::kDesc.items.end());
    }
    const auto address = std::ranges::find(imu::kDesc.items, imu::kAddress, &defs::ItemDesc::id);
    REQUIRE(address != imu::kDesc.items.end());
    CHECK(address->has_min);
    CHECK(address->min_bits == 40U);
    CHECK(address->max_bits == 105U);
}
