// imu.i2c's model setting and its address check (imu_i2c I2, imu_i2c/D-3, imu_i2c/D-27, imu_i2c/D-28).
#include "doctest.h"
#include "diag_active.hpp"
#include "fake_bus_master.hpp"
#include "fake_imu_bus.hpp"
#include "imu_test_support.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/modules.hpp"
#include "mod_imu_i2c/publisher.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_kv.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <initializer_list>
#include <memory>
#include <thread>
#include <vector>

namespace {
namespace defs = drivelink::protocol::defs;
namespace imu = defs::imu_i2c;
namespace bus = defs::bus_i2c;
namespace codes = defs::diag::codes::imu_i2c;

// Manual scheduling with the BNO055 fake bus.
struct ManualScheduling : module_test::Manual {
    ManualScheduling() : module_test::Manual([] {
        fake_imu_bus::reset();
        fake_bus_master::i2c.calls.clear();
    }) {}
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

using imu_test::initFailed;
} // namespace

TEST_CASE("imu.i2c: model defaults to bno055 and the BNO055 starts at 0x28 and 0x29")
{
    const auto model = std::ranges::find(imu::kDesc.items, imu::kModel, &defs::ItemDesc::id);
    REQUIRE(model != imu::kDesc.items.end());
    CHECK(model->type == defs::ValueType::Enum);
    CHECK(defs::hasFlag(*model, defs::ItemFlag::RebootRequired));

    for (const uint8_t address : std::initializer_list<uint8_t>{0x28, 0x29}) {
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
    CHECK((model->budget(10'000) == mod_bus::RegisterBudget{.transfers = 1, .bytes = 54}));
    CHECK(std::unique_ptr<mod_imu_i2c::Model>(mod_imu_i2c::makeModel(1, 0, fake_imu_bus::devices[0], state)) != nullptr);
    CHECK(mod_imu_i2c::makeModel(2, 0, fake_imu_bus::devices[0], state) == nullptr);
}

TEST_CASE("imu.i2c: the retired param ids stay out of the descriptor")
{
    for (const uint16_t id : std::initializer_list<uint16_t>{1, 2, 4, 5, 7}) {
        CAPTURE(id);
        CHECK(std::ranges::find(imu::kDesc.items, id, &defs::ItemDesc::id) == imu::kDesc.items.end());
    }
    const auto address = std::ranges::find(imu::kDesc.items, imu::kAddress, &defs::ItemDesc::id);
    REQUIRE(address != imu::kDesc.items.end());
    CHECK(address->has_min);
    CHECK(address->min_bits == 40U);
    CHECK(address->max_bits == 105U);
}

namespace {
// A model whose next read outcome the test sets (imu_i2c I3, step 2).
struct StubModel final : mod_imu_i2c::Model {
    mod_imu_i2c::ReadOutcome next;
    float accel_x = 0;
    mod_imu_i2c::TickInfo last_tick;
    mod_bus::RegisterBudget budget(uint32_t) const override { return {.transfers = 1, .bytes = 15}; }
    bool addressValid(uint8_t) const override { return true; }
    core_os::Err init(mod_imu_i2c::InitFailure &) override { return 0; }
    bool sampling() const override { return true; }
    mod_imu_i2c::ReadOutcome readSample(const mod_imu_i2c::TickInfo &tick, mod_imu_i2c::Sample &out) override
    {
        last_tick = tick;
        out.accel[0] = accel_x;
        return next;
    }
    uint16_t availability() const override { return 0xB0; }
    core::Status runAction(uint16_t, const core::ActionArgs &, core::ActionOut &) override { return {}; }
};
} // namespace

TEST_CASE("imu.i2c: the publisher keeps the sample on NoNewData and invalidates it on NotReady")
{
    ManualScheduling manual;
    StubModel model;
    mod_imu_i2c::State state;
    mod_imu_i2c::SamplePublisher publisher;
    const auto tick = [&] { publisher.tick(model, state, 10'000, 0); };
    const auto wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds(2)); };

    model.accel_x = 1.5F;
    const auto before = core_os::nowUs();
    tick();
    CHECK(model.last_tick.now_us >= before);
    CHECK(model.last_tick.now_us <= core_os::nowUs());
    CHECK(model.last_tick.period_us == 10'000U);
    CHECK(state.status.valid);
    CHECK(state.status.count == 1U);
    CHECK(state.status.available == 0xB0);
    CHECK(state.sample.accel[0] == doctest::Approx(1.5F));
    CHECK(state.status.age_us == 0U); // no time of its own: the read's midpoint

    // NoNewData: the last sample stays, valid and count unchanged, age advancing.
    model.next = mod_imu_i2c::ReadOutcome::noNewData();
    model.accel_x = 9.0F;
    wait();
    tick();
    CHECK(state.status.valid);
    CHECK(state.status.count == 1U);
    CHECK(state.status.age_us > 0U);
    CHECK(state.sample.accel[0] == doctest::Approx(1.5F));
    const auto aged = state.status.age_us;
    wait();
    tick();
    CHECK(state.status.age_us > aged);

    // NotReady: valid false, no ReadFailed, the count kept.
    model.next = mod_imu_i2c::ReadOutcome::notReady();
    tick();
    CHECK_FALSE(state.status.valid);
    CHECK(state.status.count == 1U);
    CHECK(diag_active::active(codes::kReadFailed).value_or(false) == false);
    CHECK(state.sample.accel[0] == doctest::Approx(1.5F));

    // Failed raises ReadFailed; the next fresh sample clears it.
    model.next = mod_imu_i2c::ReadOutcome::failed(-1);
    tick();
    CHECK_FALSE(state.status.valid);
    CHECK(diag_active::active(codes::kReadFailed).value_or(true));
    model.next = mod_imu_i2c::ReadOutcome::fresh();
    model.accel_x = 2.0F;
    tick();
    CHECK(state.status.valid);
    CHECK(state.status.count == 2U);
    CHECK(state.sample.accel[0] == doctest::Approx(2.0F));
    CHECK(diag_active::active(codes::kReadFailed).value_or(false) == false);

    // A sample with its own time is published with its age (imu_i2c/D-60).
    model.next = mod_imu_i2c::ReadOutcome::freshAt(core_os::nowUs() - 4'000);
    tick();
    CHECK(state.status.valid);
    CHECK(state.status.count == 3U);
    CHECK(state.status.age_us >= 4'000U);
}
