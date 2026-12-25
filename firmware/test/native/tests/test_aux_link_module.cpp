// link.aux (mod_aux_link) and bus.sim (mod_bus) in a Core: the node's binds,
// signals and diag codes, NRST, the rate-limited records, the paused-action
// rule, and a simulated aux coming, going and losing exchanges. Ticks run
// through Loop::runTick, so the real-time guard covers a real-time loop.
// The clock is the real one: timeouts are waited out with short sleeps,
// until what they lead to is seen, never for a fixed time.

#include "doctest.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>

#include "bus_sim.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_test_modules.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "diag_active.hpp"
#include "drivelink/aux_common/configure_check.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/gen/type_actuator_mock.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_mock/modules.hpp"
#include "armable_core.hpp"
#include "aux_module_manual.hpp"
#include "native_reset_line.hpp"
#include "real_clock.hpp"

namespace {

namespace defs = drivelink::protocol::defs;
namespace la = defs::link_aux;
namespace bs = defs::bus_sim;
namespace codes = defs::diag::codes::link_aux;
namespace fx = defs::fixture_full;
using diag_active::activeIs;
using diag_active::safetyActive;
using mod_aux_link::LinkState;
using module_test::reports;
using module_test::storedLoop;

constexpr uint8_t kLink = la::kTypeId;
constexpr uint8_t kBus = bs::kTypeId;
struct Options {
    bool realtime = false;
    uint8_t transport = 1; ///< bus.sim: 1 SPI, 2 I2C
    uint16_t present_mask = 0xFFFF;
    uint16_t loss_permille = 0;
    uint8_t node_id = 0;
    uint8_t nrst = defs::kNoGpio;
    uint16_t timeout_ms = 0;
    bool wire_bus = true;
    bool with_paused_action = false; ///< a fixture.full (a paused action) on the same loop
};

std::array<const core::ModuleType *, 6> moduleTypes()
{
    return {&mod_bus::sim::kBusSimType, &mod_aux_link::kAuxLinkType, mod_mock::kTypes[0], mod_mock::kTypes[1],
            mod_mock::kTypes[2], &testmod::kFullType};
}

/// Loop 0 with bus.sim (instance 0) and link.aux (instance 0) on it; loop 1
/// (real-time) with an actuator.mock whose input a command group targets,
/// which ARM needs.
struct Fixture : module_test::CoreRig {
    AuxFirmwareVersion version;
    std::array<const core::ModuleType *, 6> types = moduleTypes();

    explicit Fixture(const Options &o = {})
    {
        std::vector<core::persist::StoredInstance> layout{
            storedLoop(100, o.realtime),
            {kBus, 0, 0, "bus",
             {{bs::kTransport, o.transport}, {bs::kPresentMask, o.present_mask}, {bs::kLossPermille, o.loss_permille}}},
            {kLink, 0, 0, "aux0",
             {{la::kNodeId, o.node_id}, {la::kNrst, o.nrst}, {la::kTimeoutMs, o.timeout_ms}}},
            storedLoop(100, true, 1),
            {defs::actuator_mock::kTypeId, 0, 1, "motor", {}}};
        if (o.wire_bus) {
            layout[2].pairs.push_back({la::kBus, defs::wiringRef(kBus, 0)});
        }
        if (o.with_paused_action) {
            layout.push_back({fx::kTypeId, 0, 0, "full", {}});
        }
        armable_core::start(c, store, types, layout);
    }

    void runLoops() override
    {
        c.loop(0).runTick(1);
        c.loop(1).runTick(1);
    }

    /// Tick about every millisecond until `done` (real_clock::waitUntil): for what link.aux times on the real clock (its timeout).
    bool tickUntilFor(const std::function<bool()> &done)
    {
        return real_clock::waitUntil(done, [&] { tick(); });
    }

    bool tickUntil(LinkState state, int max_ticks = 600)
    {
        for (int i = 0; i < max_ticks; ++i) {
            if (linkState() == state) {
                return true;
            }
            tick();
        }
        return linkState() == state;
    }

    LinkState linkState() const { return static_cast<LinkState>(bits(kLink, la::kState)); }

    core::Status set(uint8_t type, uint16_t id, uint32_t value) { return trySet(type, id, value); }
};

} // namespace

TEST_CASE("link.aux on bus.sim reaches cyclic and arms (SPI and I2C)")
{
    for (const bool i2c : {false, true}) {
        CAPTURE(i2c);
        Options o;
        o.transport = i2c ? 2 : 1;
        o.node_id = i2c ? 0x0A : 3;
        Fixture f(o);
        REQUIRE(f.running(kBus));
        REQUIRE(f.running(kLink));
        CHECK(safetyActive(codes::kLinkDown));
        CHECK(f.c.arm().detail == core::Detail::BlocksArm);
        REQUIRE(f.tickUntil(LinkState::Cyclic));
        f.tick();
        CHECK_FALSE(safetyActive(codes::kLinkDown));
        CHECK_FALSE(safetyActive(codes::kVersionMismatch));
        CHECK_FALSE(safetyActive(codes::kTimeoutTooShort));
        CHECK(f.bits(kLink, la::kLinkVersion) == drivelink::protocol::aux_link::kVersion);
        CHECK(f.bits(kLink, la::kFwVersion) == 0x000701U);
        CHECK(f.bits(kLink, la::kBuildId) == 0x51A0C0DEU);
        CHECK(f.bits(kLink, la::kMcu) == 1U);
        CHECK(f.bits(kLink, la::kTransport) == (i2c ? 2U : 1U));
        CHECK(f.bits(kLink, la::kProgram) == 0U);
        CHECK(f.bits(kLink, la::kResetCount) == 0U);
        CHECK(f.bits(kLink, la::kLastRefusal) == 0U);
        // 100 Hz: 3 periods + 5 ms + one exchange, rounded up.
        CHECK(f.bits(kLink, la::kEffectiveTimeoutMs) == (i2c ? 38U : 36U));
        CHECK(f.bits(kLink, la::kGoodCycles) > 0U);
        CHECK(f.bits(kBus, bs::kExchanges) > 0U);
        REQUIRE(f.tryArm().ok());
        const uint32_t good = f.bits(kLink, la::kGoodCycles);
        const uint32_t lost = f.bits(kLink, la::kLostCycles);
        f.tick(50);
        CHECK(f.c.armStatus() == core::ArmStatus::Armed);
        CHECK(f.bits(kLink, la::kGoodCycles) == good + 50U);
        CHECK(f.bits(kLink, la::kLostCycles) == lost);
        CHECK(f.bits(kLink, la::kReplyAgeUs) < 20000U);
        f.c.disarm();
        f.tick();
    }
}

TEST_CASE("link.aux: the link pins' settings, and DriveNotApplied while the aux lacks a level")
{
    using drivelink::hwcaps::DriveLevel;
    using Fn = drivelink::hwcaps::PinFunction;
    struct Role {
        uint8_t transport;
        uint16_t id;
        Fn fn;
    };
    for (const Role &role : {Role{1, la::kMisoDrive, Fn::SpiMiso}, Role{2, la::kSdaDrive, Fn::I2cSda},
                             Role{2, la::kSclDrive, Fn::I2cScl}}) {
        CAPTURE(role.id);
        Options o;
        o.realtime = true;
        o.transport = role.transport;
        o.node_id = role.transport == 2 ? 0x0A : 3;
        Fixture f(o);
        const auto level = [&] { return static_cast<DriveLevel>(mod_bus::sim::simLinkDrive(o.node_id, role.fn)); };
        REQUIRE(f.tickUntil(LinkState::Cyclic));
        CHECK(level() == DriveLevel::Medium);

        const auto change = [&](DriveLevel setting) {
            REQUIRE(f.set(kLink, role.id, static_cast<uint32_t>(setting)).ok());
            REQUIRE(f.tickUntil(LinkState::Cyclic));
            f.tick();
        };
        change(DriveLevel::VeryHigh);
        CHECK(activeIs(codes::kDriveNotApplied, true));
        CHECK(level() == DriveLevel::Medium);
        REQUIRE(f.tryArm().ok()); // a warning
        f.c.disarm();
        f.tick();
        change(DriveLevel::High);
        CHECK(activeIs(codes::kDriveNotApplied, false));
        CHECK(level() == DriveLevel::High);
    }
}

TEST_CASE("link.aux on a real-time loop: cyclic and armed, allocation-free")
{
    Options o;
    o.realtime = true;
    Fixture f(o);
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    REQUIRE(f.tryArm().ok());
    f.tick(100);
    CHECK(f.c.armStatus() == core::ArmStatus::Armed);
    CHECK(f.linkState() == LinkState::Cyclic);
}

TEST_CASE("link.aux without an aux: LinkDown blocks ARM")
{
    Options o;
    o.present_mask = 0;
    Fixture f(o);
    f.tick(200);
    CHECK(f.linkState() == LinkState::Down);
    CHECK(safetyActive(codes::kLinkDown));
    CHECK(f.c.arm().detail == core::Detail::BlocksArm);
    CHECK(f.bits(kLink, la::kGoodCycles) == 0U);
    CHECK(f.bits(kLink, la::kReplyAgeUs) == UINT32_MAX);
    // The aux appears: the link comes up by itself.
    REQUIRE(f.set(kBus, bs::kPresentMask, 1).ok());
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    CHECK_FALSE(safetyActive(codes::kLinkDown));
    REQUIRE(f.tryArm().ok());
}

TEST_CASE("link.aux: an aux vanishing while armed disarms; LinkLost clears after the disarm")
{
    Fixture f;
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    REQUIRE(f.tryArm().ok());
    f.tick();
    REQUIRE(f.set(kBus, bs::kPresentMask, 0).ok());
    // Lost cycles count until the effective timeout passes.
    REQUIRE(f.tickUntilFor([&] { return f.c.armStatus() == core::ArmStatus::Fault; }));
    CHECK(safetyActive(codes::kLinkDown));
    f.tick(2);
    // The core disarmed; the node saw it and cleared LinkLost, so the Fault
    // can be acknowledged, while LinkDown keeps ARM blocked.
    CHECK_FALSE(safetyActive(codes::kLinkLost));
    REQUIRE(f.c.acknowledgeFault().ok());
    CHECK(f.c.arm().detail == core::Detail::BlocksArm);
    CHECK(f.bits(kLink, la::kLostCycles) > 0U);

    // A fresh aux comes back: a new session, the reset recorded.
    REQUIRE(f.set(kBus, bs::kPresentMask, 0xFFFF).ok());
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    CHECK(f.bits(kLink, la::kResetCount) == 1U);
    const auto resets = reports(codes::kAuxReset);
    REQUIRE(resets.size() == 1U);
    CHECK(resets[0].arg0 != resets[0].arg1);
    CHECK(resets[0].instance == 0U);
    REQUIRE(f.tryArm().ok());
}

TEST_CASE("bus.sim: simChannel and setSimEncoder follow present_mask, from another thread too")
{
    CHECK_FALSE(mod_bus::sim::setSimEncoder(0, 0, 1)); // no bus.sim running
    {
        Fixture f;
        REQUIRE(f.tickUntil(LinkState::Cyclic));
        mod_bus::sim::SimChannelState state;
        REQUIRE(mod_bus::sim::simChannel(0, 0, state));
        CHECK_FALSE(state.open); // no channels yet (Phase 5b)
        REQUIRE(mod_bus::sim::setSimEncoder(0, 1, 1234));
        REQUIRE(mod_bus::sim::simChannel(0, 1, state));
        CHECK(state.encoder_count == 1234);
        CHECK_FALSE(mod_bus::sim::simChannel(0, drivelink::protocol::aux_link::kMaxChannels, state));
        CHECK_FALSE(mod_bus::sim::simChannel(1, 0, state)); // no node attached there

        // A plant thread reads and writes while the loop removes and boots
        // the aux, concurrently with the set's tick and the ticks after it.
        // Each step then waits for the plant's next calls, so they meet every
        // state however late the scheduler starts or runs the thread.
        std::atomic<bool> stop{false};
        std::atomic<int> calls{0};
        std::thread plant([&] {
            mod_bus::sim::SimChannelState s;
            while (!stop.load()) {
                (void)mod_bus::sim::simChannel(0, 0, s);
                (void)mod_bus::sim::setSimEncoder(0, 1, 7);
                calls.fetch_add(1);
            }
        });
        bool met_every_state = true;
        for (int i = 0; i < 20; ++i) {
            REQUIRE(f.set(kBus, bs::kPresentMask, (i % 2) != 0 ? 0xFFFFU : 0U).ok());
            f.tick(3);
            const int before = calls.load();
            met_every_state = met_every_state && real_clock::waitUntil([&] { return calls.load() > before; });
        }
        stop.store(true);
        plant.join();
        CHECK(met_every_state);
        REQUIRE(f.set(kBus, bs::kPresentMask, 0).ok());
        f.tick();
        CHECK_FALSE(mod_bus::sim::simChannel(0, 0, state));
    }
    // Destroyed: no bus.sim is listed any more.
    mod_bus::sim::SimChannelState state;
    CHECK_FALSE(mod_bus::sim::simChannel(0, 0, state));
}

TEST_CASE("link.aux: records are capped at one per second per code")
{
    Fixture f;
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    for (int i = 0; i < 2; ++i) {
        REQUIRE(f.set(kBus, bs::kPresentMask, 0).ok());
        f.tick(3);
        REQUIRE(f.set(kBus, bs::kPresentMask, 0xFFFF).ok());
        REQUIRE(f.tickUntil(LinkState::Cyclic));
    }
    CHECK(f.bits(kLink, la::kResetCount) == 2U);
    CHECK(reports(codes::kAuxReset).size() == 1U);
    CHECK(core_os::native::counterTotal(codes::kRecordsDropped, 0) == 1U);
}

TEST_CASE("link.aux: loss_permille loses cycles without dropping the link")
{
    Options o;
    o.loss_permille = 100;
    Fixture f(o);
    REQUIRE(f.tickUntil(LinkState::Cyclic, 2000));
    const uint32_t lost = f.bits(kLink, la::kLostCycles);
    f.tick(400);
    CHECK(f.linkState() == LinkState::Cyclic);
    CHECK(f.bits(kBus, bs::kDropped) > 0U);
    // Each dropped exchange loses its own cycle; the one after it carries a
    // reply that echoes no request the aux got.
    CHECK(f.bits(kLink, la::kLostCycles) - lost >= 40U);
    CHECK(f.bits(kLink, la::kLostCycles) - lost <= 80U);
    CHECK(core_os::native::counterTotal(codes::kReplyCrcError, 0) +
              core_os::native::counterTotal(codes::kReplySeqError, 0) >
          0U);
}

TEST_CASE("link.aux: timeout_ms, the floor and TimeoutTooShort")
{
    Options o;
    o.timeout_ms = 20; // the floor at 100 Hz is 36 ms
    Fixture f(o);
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    CHECK(f.bits(kLink, la::kEffectiveTimeoutMs) == 20U);
    CHECK(safetyActive(codes::kTimeoutTooShort));
    CHECK(f.c.arm().detail == core::Detail::BlocksArm);
    // A longer timeout is sent by a new CONFIGURE (disarmed), and fits.
    REQUIRE(f.set(kLink, la::kTimeoutMs, 200).ok());
    f.tick();
    CHECK(f.bits(kLink, la::kEffectiveTimeoutMs) == 200U);
    CHECK_FALSE(safetyActive(codes::kTimeoutTooShort));
    REQUIRE(f.tickUntil(LinkState::Cyclic));
    f.tick();
    REQUIRE(f.tryArm().ok());
    // Locked while armed.
    CHECK(f.set(kLink, la::kTimeoutMs, 300).result == core::Result::Armed);
}

TEST_CASE("link.aux start: InitFailed stages and NRST held released")
{
    SUBCASE("no bus")
    {
        Options o;
        o.wire_bus = false;
        Fixture f(o);
        CHECK_FALSE(f.running(kLink));
        const auto fails = reports(codes::kInitFailed);
        REQUIRE(fails.size() == 1U);
        CHECK(fails[0].arg0 == 1U);
    }
    SUBCASE("a node id the bus cannot reach")
    {
        Options o;
        o.node_id = 16; // bus.sim on SPI: 0..15
        Fixture f(o);
        CHECK_FALSE(f.running(kLink));
        const auto fails = reports(codes::kInitFailed);
        REQUIRE(fails.size() == 1U);
        CHECK(fails[0].arg0 == 2U);
    }
    SUBCASE("NRST")
    {
        Options o;
        o.nrst = 21;
        {
            Fixture f(o);
            REQUIRE(f.running(kLink));
            CHECK(mod_aux_link::native::resetLine(21) == mod_aux_link::native::ResetLineState::Released);
            REQUIRE(f.tickUntil(LinkState::Cyclic));
        }
        CHECK(mod_aux_link::native::resetLine(21) == mod_aux_link::native::ResetLineState::Closed);
        mod_aux_link::native::failNextResetLine();
        Fixture f(o);
        CHECK_FALSE(f.running(kLink));
        const auto fails = reports(codes::kInitFailed);
        REQUIRE(fails.size() == 1U);
        CHECK(fails[0].arg0 == 3U);
        CHECK(fails[0].err == -1);
        // The node id was released again: nothing holds it.
        CHECK(f.running(kBus));
    }
}

TEST_CASE("Paused actions: refused while armed on a loop that hosts link.aux, allowed disarmed")
{
    testmod::reset();
    Options o;
    o.with_paused_action = true;
    Fixture f(o);
    REQUIRE(f.running(fx::kTypeId));
    CHECK(f.c.loop(0).refusesPauseWhileArmed());
    CHECK_FALSE(f.c.loop(0).realtime());
    const core::Ref calibrate{fx::kTypeId, 0, fx::kCalibrate};
    core::ActionOut out;
    f.c.params().setArmed(true);
    const core::Status refused = f.c.runAction(calibrate, {}, out);
    CHECK(refused.result == core::Result::Armed);
    CHECK(refused.detail == core::Detail::LockedWhileArmed);
    f.c.params().setArmed(false);
    std::atomic<bool> done{false};
    core::Status status;
    std::thread config([&] {
        status = f.c.runAction(calibrate, {}, out);
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        f.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    config.join();
    CHECK(status.ok());
}

TEST_CASE("Paused actions: a non-real-time loop without link.aux still allows them armed")
{
    testmod::reset();
    Manual manual;
    core_os::KvStore store;
    core::Core c{core::CoreConfig{}};
    const auto types = moduleTypes();
    module_test::boot(c, store, types,
                      std::vector<core::persist::StoredInstance>{storedLoop(100, false), {fx::kTypeId, 0, 0, "full", {}}});
    REQUIRE(c.start().ok());
    CHECK_FALSE(c.loop(0).refusesPauseWhileArmed());
    c.params().setArmed(true);
    const core::Ref calibrate{fx::kTypeId, 0, fx::kCalibrate};
    core::ActionOut out;
    std::atomic<bool> done{false};
    core::Status status;
    std::thread config([&] {
        status = c.runAction(calibrate, {}, out);
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        c.loop(0).runTick(1);
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    config.join();
    CHECK(status.ok());
    c.params().setArmed(false);
}

TEST_CASE("Aux CONFIGURE rejects a board-reserved timer without consuming the alternate timer")
{
    namespace aux = drivelink::aux_common;
    namespace wire = drivelink::protocol::aux_link;
    namespace hw = drivelink::hwcaps;
    aux::Board board{};
    board.hardware = &hw::kBoardWeactMiniStm32h723;
    board.max_channels = 2;
    board.limits.servo_freq_min_hz = 50;
    board.limits.servo_freq_max_hz = 50;
    wire::ConfigureRequest request{};
    request.count = 2;
    for (uint8_t i = 0; i < request.count; ++i) {
        request.channels[i].cls = wire::ChannelClass::Servo;
        request.channels[i].servo = {
            .pwm_pin = hw::stm32Pin('A', 0), .pwm_freq_hz = 50,
            .unit = static_cast<uint8_t>(i == 0 ? 5 : 2),
        };
    }
    aux::Plan plan{};
    hw::LayoutChecker checker;
    const auto result = aux::checkConfigure(board, request, plan, checker);
    CHECK(result.results[0] == wire::ConfigResult::OutOfRange);
    CHECK(result.results[1] == wire::ConfigResult::Ok);
    CHECK(plan.channels[1].pins[0].unit == 2);
}
