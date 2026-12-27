// core: the boot. Creation and tick order from the wiring, ctx.ref(), failed
// and invalid instances and what is wired to them, offline param writes.

#include "doctest.h"

#include <array>
#include <vector>

#include "core/core.hpp"
#include "core_test_modules.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"

using namespace testmod;
using core::InstanceState;

namespace {

namespace codes = drivelink::protocol::defs::diag::codes;
constexpr uint8_t kCtl = core::kFactoryControlLoop;
constexpr uint8_t kSen = core::kFactorySensorLoop;

/// An actuator, a controller and a feedback in one loop, the controller
/// listed between them, plus one more feedback and actuator pair in the other
/// order in the sensor loop.
std::vector<Inst> controllerLayout()
{
    return {
        {act::kTypeId, 0, kCtl, "act0", {{act::kPin, 4}}},
        {wd::kTypeId, 0, kCtl, "ctl0",
         {{wd::kFeedback, wire(fb::kTypeId, 0)}, {wd::kActuator, wire(act::kTypeId, 0)}, {wd::kGain, f(3.0f)}}},
        {fb::kTypeId, 0, kCtl, "fb0", {{fb::kPin, 5}}},
        {wd::kTypeId, 1, kSen, "ctl1", {{wd::kFeedback, wire(fb::kTypeId, 1)}, {wd::kActuator, wire(act::kTypeId, 1)}}},
        {fb::kTypeId, 1, kSen, "fb1"},
        {act::kTypeId, 1, kSen, "act1"},
    };
}

} // namespace

TEST_CASE("Boot: creation is dependencies first, the tick order feedback, controller, actuator")
{
    reset();
    core_os::KvStore store;
    core::Core c(testConfig());
    bootWith(c, store, controllerLayout());
    CHECK(c.instanceCount() == 8);
    CHECK(c.instancesFailed() == 0);
    CHECK_FALSE(c.layoutInvalid());
    CHECK(core_os::native::recordedReports().empty());

    const int a0 = key(act::kTypeId, 0), w0 = key(wd::kTypeId, 0), f0 = key(fb::kTypeId, 0);
    const int a1 = key(act::kTypeId, 1), w1 = key(wd::kTypeId, 1), f1 = key(fb::kTypeId, 1);
    // Stable: the lowest ready index first.
    CHECK(world().create_log == std::vector<int>{a0, f0, w0, f1, a1, w1});

    c.loop(kCtl).runTick(1);
    CHECK(world().tick_log == std::vector<int>{f0, w0, a0});
    world().tick_log.clear();
    c.loop(kSen).runTick(1);
    CHECK(world().tick_log == std::vector<int>{f1, w1, a1});
}

TEST_CASE("Boot: ctx.ref() gives the wired instance")
{
    reset();
    core_os::KvStore store;
    core::Core c(testConfig());
    bootWith(c, store, controllerLayout());
    auto *w0 = static_cast<WiredModule *>(world().objects.at(key(wd::kTypeId, 0)));
    CHECK(w0->feedback_obj == world().objects.at(key(fb::kTypeId, 0)));
    CHECK(w0->actuator_obj == world().objects.at(key(act::kTypeId, 0)));
    CHECK(w0->peer_obj == nullptr);   // unwired
    CHECK(w0->not_a_ref == nullptr);  // gain is no ref
    CHECK(w0->gain == 3.0f);
    CHECK(w0->feedback == wire(fb::kTypeId, 0));
}

TEST_CASE("Boot: a failed instance leaves what is wired to it out, transitively, and its config survives SAVE")
{
    reset();
    core_os::KvStore store;
    std::vector<Inst> layout = controllerLayout();
    // ctl2 is wired (peer) to ctl0, which is wired to fb0.
    layout.push_back({wd::kTypeId, 2, kCtl, "ctl2", {{wd::kPeer, wire(wd::kTypeId, 0)}, {wd::kGain, f(7.0f)}}});
    writeLayout(store, layout);
    {
        core::Core c(testConfig());
        world().fail_start.push_back(key(fb::kTypeId, 0));
        REQUIRE(bootCore(c, store).ok());
        CHECK(stateOf(c, fb::kTypeId, 0) == InstanceState::Failed);
        CHECK(stateOf(c, wd::kTypeId, 0) == InstanceState::DependencyMissing);
        CHECK(stateOf(c, wd::kTypeId, 2) == InstanceState::DependencyMissing);
        CHECK(stateOf(c, act::kTypeId, 0) == InstanceState::Running); // a dependency, not a dependent
        CHECK(c.instanceCount() == 6);
        CHECK(c.instancesFailed() == 3);
        CHECK_FALSE(c.layoutInvalid());

        CHECK(module_test::reports(codes::core::kInstanceStartFailed).size() == 1);
        const auto missing = module_test::reports(codes::core::kDependencyMissing);
        REQUIRE(missing.size() == 2);
        CHECK(missing[0].arg0 == static_cast<uint32_t>(key(wd::kTypeId, 0)));
        CHECK(missing[0].arg1 == wire(fb::kTypeId, 0));
        CHECK(missing[1].arg0 == static_cast<uint32_t>(key(wd::kTypeId, 2)));
        CHECK(missing[1].arg1 == wire(wd::kTypeId, 0));

        // The control loop ticks only what runs.
        c.loop(kCtl).runTick(1);
        CHECK(world().tick_log == std::vector<int>{key(act::kTypeId, 0)});

        // The config of what didn't start is kept, and SAVE writes it.
        CHECK(getParam(c, wd::kTypeId, 2, wd::kGain) == f(7.0f));
        REQUIRE(c.save().ok());
    }
    reset();
    core::Core c(testConfig());
    REQUIRE(bootCore(c, store).ok());
    CHECK(c.instanceCount() == 9);
    CHECK(getParam(c, wd::kTypeId, 2, wd::kGain) == f(7.0f));
    CHECK(getParam(c, fb::kTypeId, 0, fb::kPin) == 5);
    auto *w2 = static_cast<WiredModule *>(world().objects.at(key(wd::kTypeId, 2)));
    CHECK(w2->peer_obj == world().objects.at(key(wd::kTypeId, 0)));
}

TEST_CASE("Boot: an invalid layout entry is left out and sets layout_invalid")
{
    reset();
    core_os::KvStore store;
    writeLayout(store, {
                           {0x66, 0, kCtl, "gone"},                          // a type this firmware lacks
                           {act::kTypeId, 0, kCtl, "act0", {{act::kPin, 13}}}, // a pin the policy no longer allows
                           {wd::kTypeId, 0, kCtl, "ctl0", {{wd::kActuator, wire(act::kTypeId, 0)}}},
                           {fb::kTypeId, 0, kCtl, "fb0"},
                       });
    core::Core c(testConfig());
    REQUIRE(bootCore(c, store).ok());
    CHECK(c.layoutInvalid());
    CHECK(c.findRecord(0x66, 0) == nullptr);
    CHECK(stateOf(c, act::kTypeId, 0) == InstanceState::Invalid);
    CHECK(stateOf(c, wd::kTypeId, 0) == InstanceState::DependencyMissing);
    CHECK(stateOf(c, fb::kTypeId, 0) == InstanceState::Running);
    CHECK(c.instanceCount() == 3);
    CHECK(c.instancesFailed() == 3);
    CHECK(world().create_log == std::vector<int>{key(fb::kTypeId, 0)});

    const auto invalid = module_test::reports(codes::core::kLayoutInvalid);
    REQUIRE(invalid.size() == 2);
    CHECK(invalid[0].arg0 == 0x6600);
    CHECK(invalid[0].arg1 == static_cast<uint32_t>(Detail::UnknownType));
    CHECK(invalid[1].arg0 == static_cast<uint32_t>(key(act::kTypeId, 0)));
    CHECK(invalid[1].arg1 == static_cast<uint32_t>(Detail::GpioNotAllowed));
    const auto missing = module_test::reports(codes::core::kDependencyMissing);
    REQUIRE(missing.size() == 1);
    CHECK(missing[0].arg1 == wire(act::kTypeId, 0));
    // The invalid entry's config is there to fix.
    CHECK(getParam(c, act::kTypeId, 0, act::kPin) == 13);
}

TEST_CASE("Boot: labels are unique, and the system params load before the loops start")
{
    reset();
    core_os::KvStore store;
    writeLayout(store, {{fx::kTypeId, 0, kCtl, "same"}, {fx::kTypeId, 1, kCtl, "same"}, {fx::kTypeId, 2, kCtl, ""},
                        {defs::kLoopTypeId, 1, core::kNoLoop, "sensor", {{lp::kRateHz, 50}}}});
    core::Core c(testConfig());
    REQUIRE(bootCore(c, store).ok());
    CHECK(stateOf(c, fx::kTypeId, 1) == InstanceState::Invalid);
    CHECK(stateOf(c, fx::kTypeId, 2) == InstanceState::Invalid);
    const auto invalid = module_test::reports(codes::core::kLayoutInvalid);
    REQUIRE(invalid.size() == 2);
    CHECK(invalid[0].arg1 == static_cast<uint32_t>(Detail::LabelInUse));
    CHECK(invalid[1].arg1 == static_cast<uint32_t>(Detail::BadLabel));
    CHECK(c.loop(kSen).periodUs() == 20000);
    REQUIRE(c.start().ok());
    CHECK(c.isRunning());
    c.stop();
}

TEST_CASE("Boot: a param set on an instance that isn't running goes to its shadow")
{
    reset();
    core_os::KvStore store;
    writeLayout(store, {{fx::kTypeId, 0, kCtl, "a"}, {fx::kTypeId, 1, kCtl, "b"}});
    world().mode = StartMode::FailStage; // both fail
    {
        core::Core c(testConfig());
        REQUIRE(bootCore(c, store).ok());
        CHECK(stateOf(c, fx::kTypeId, 0) == InstanceState::Failed);
        CHECK_FALSE(c.nvsDirty());

        std::array<uint32_t, 2> applied{};
        const std::array<core::SetEntry, 2> batch{entry(fx::kTypeId, 0, fx::kGain, f(5000.0f)),
                                                  entry(fx::kTypeId, 1, fx::kLevel, 9)};
        core::PendingSet p;
        REQUIRE(c.params().stage(batch, applied, p).ok());
        CHECK_FALSE(p.active()); // done on the caller
        CHECK(applied[0] == f(1000.0f));
        CHECK(getParam(c, fx::kTypeId, 0, fx::kGain) == f(1000.0f));
        CHECK(getParam(c, fx::kTypeId, 1, fx::kLevel) == 9);
        CHECK(c.nvsDirty());

        // Not with a system param, and the rules still apply.
        const std::array<core::SetEntry, 2> mixed{entry(fx::kTypeId, 0, fx::kGain, f(1.0f)),
                                                  entry(defs::kLoopTypeId, 1, lp::kRateHz, 50)};
        CHECK(c.params().set(mixed, applied).detail == Detail::CrossLoopBatch);
        const core::SetEntry ro = entry(fx::kTypeId, 0, fx::kCount, 1);
        CHECK(c.params().set({&ro, 1}, applied).detail == Detail::ReadOnly);
        c.params().setArmed(true);
        const core::SetEntry locked = entry(fx::kTypeId, 0, fx::kMode, 2);
        CHECK(c.params().set({&locked, 1}, applied).result == Result::Armed);
        c.params().setArmed(false);
        REQUIRE(c.save().ok());
    }
    reset();
    core::Core c(testConfig());
    REQUIRE(bootCore(c, store).ok());
    CHECK(c.instanceCount() == 4);
    CHECK(world().created[0]->gain == 1000.0f);
    CHECK(world().created[1]->level == 9);
}

TEST_CASE("Boot: the PSRAM that came up closes the S3's pin groups for the layout and the link")
{
    namespace grp = drivelink::hwcaps::pin_group;
    const auto &s3 = drivelink::hwcaps::kBoardEsp32s3Devkit;
    const std::array<std::pair<core_os::PsramMode, uint8_t>, 4> cases{{
        {core_os::PsramMode::None, grp::kNone},
        {core_os::PsramMode::NotFound, grp::kPsram},
        {core_os::PsramMode::Quad, grp::kPsram},
        {core_os::PsramMode::Octal, static_cast<uint8_t>(grp::kOctal | grp::kPsram)},
    }};
    for (const auto &[mode, closed] : cases) {
        reset();
        core_os::native::setPsramMode(mode);
        core_os::KvStore store;
        const core::BootPlan plan = core::prepareBoot(store, s3);
        CHECK(plan.closed_pin_groups == closed);
        CHECK(core::bootConfig(plan, testConfig()).closed_pin_groups == closed);
    }
    reset();
    // A core that no boot configured keeps every group closed.
    CHECK(testConfig().closed_pin_groups == grp::kAll);
}

namespace {

/// Boots `c` on `insts` as a loaded configuration, which a store wouldn't hold in every case here.
core::Status bootPlan(core::Core &c, core_os::KvStore &store, const std::vector<Inst> &insts)
{
    REQUIRE(c.init(kTypes).ok());
    core::BootPlan plan = core::prepareBoot(store, test_board::kBoard);
    plan.config.found_any = plan.config.complete = true;
    plan.config.gen = plan.config.newest_gen = 1;
    for (const Inst &i : insts) {
        core::persist::StoredInstance s{i.type, i.inst, i.loop, {}, i.values};
        i.label.copy(s.label, core::kLabelBytes);
        plan.config.instances.push_back(s);
    }
    return c.boot(std::move(plan));
}

/// The one DependencyMissing report: `arg0` misses `arg1`.
void checkMissing(int arg0, uint32_t arg1)
{
    const auto missing = module_test::reports(codes::core::kDependencyMissing);
    REQUIRE(missing.size() == 1);
    CHECK(missing[0].arg0 == static_cast<uint32_t>(arg0));
    CHECK(missing[0].arg1 == arg1);
}

/// A loop for `bootPlan`.
Inst bootLoop(uint8_t id, const char *label)
{
    return {defs::kLoopTypeId, id, core::kNoLoop, label, {{lp::kRealtime, 0}}};
}

} // namespace

TEST_CASE("Boot: a core without its system instance refuses to boot")
{
    reset();
    // A system param that nothing binds: the system instance can't start.
    std::vector<defs::ItemDesc> items(sys::kDesc.items.begin(), sys::kDesc.items.end());
    defs::ItemDesc unbound{};
    unbound.id = 0x7F00;
    unbound.kind = defs::ItemKind::Param;
    unbound.name = "test.unbound";
    unbound.unit = unbound.description = "";
    items.push_back(unbound);
    defs::TypeDesc type = sys::kDesc;
    type.items = items;
    core::CoreConfig cfg = testConfig();
    cfg.system_type = &type;
    core::Core c(cfg);
    CHECK(core_os::native::reportCount(codes::core::kInstanceStartFailed) == 1);
    core_os::KvStore store;
    CHECK(c.init(kTypes).detail == Detail::StartFailed);
    for (int i = 0; i < 2; ++i) { // it isn't booted after the first try
        const core::Status st = c.boot(core::prepareBoot(store, test_board::kBoard));
        CHECK(st.result == Result::Fault);
        CHECK(st.detail == Detail::StartFailed);
    }
    CHECK(c.start().detail == Detail::NotAtBoot);
}

TEST_CASE("Boot: a second boot and a plan without a store are refused")
{
    reset();
    core_os::KvStore store;
    core::Core c(testConfig());
    REQUIRE(c.init(kTypes).ok());
    const core::Status empty = c.boot(core::BootPlan{});
    CHECK(empty.result == Result::InvalidArgument);
    CHECK(empty.detail == Detail::BadValue);
    REQUIRE(c.boot(core::prepareBoot(store, test_board::kBoard)).ok()); // the refusal changed nothing
    CHECK(c.boot(core::prepareBoot(store, test_board::kBoard)).detail == Detail::NotAtBoot);
    CHECK(c.boot(core::BootPlan{}).detail == Detail::NotAtBoot);
}

TEST_CASE("Boot: entries that the table has no room for are left out, and what needs them misses them")
{
    reset();
    core_os::KvStore store;
    core::CoreConfig cfg = testConfig(1);
    cfg.max_loops = 1; // the table holds the system, one loop and one module
    core::Core c(cfg);
    SUBCASE("a wiring target")
    {
        REQUIRE(bootPlan(c, store, {bootLoop(0, "l0"), {wd::kTypeId, 0, 0, "w", {{wd::kFeedback, wire(fb::kTypeId, 0)}}},
                                    {fb::kTypeId, 0, 0, "f"}}).ok());
        CHECK(stateOf(c, wd::kTypeId, 0) == InstanceState::DependencyMissing);
        CHECK(c.findRecord(fb::kTypeId, 0) == nullptr);
        checkMissing(key(wd::kTypeId, 0), wire(fb::kTypeId, 0));
    }
    SUBCASE("a module's loop")
    {
        REQUIRE(bootPlan(c, store, {bootLoop(0, "l0"), {fx::kTypeId, 0, 1, "m"}, bootLoop(1, "l1")}).ok());
        CHECK(stateOf(c, fx::kTypeId, 0) == InstanceState::DependencyMissing);
        CHECK(c.findRecord(defs::kLoopTypeId, 1) == nullptr);
        checkMissing(key(fx::kTypeId, 0), static_cast<uint32_t>(key(defs::kLoopTypeId, 1)));
    }
    CHECK(c.layoutInvalid());
    const auto invalid = module_test::reports(codes::core::kLayoutInvalid);
    REQUIRE(invalid.size() == 1);
    CHECK(invalid[0].arg1 == static_cast<uint32_t>(Detail::Capacity));
    CHECK(c.configuredCount() == 2);
    CHECK(c.instancesFailed() == 2); // the one left out and the one that misses it
    CHECK(c.loopCount() == 1);
    CHECK(world().create_log.empty());
}

TEST_CASE("Boot: a duplicate past the capacity makes no second record")
{
    reset();
    core_os::KvStore store;
    core::Core c(testConfig(1));
    REQUIRE(bootPlan(c, store, {bootLoop(0, "l0"), {fx::kTypeId, 0, 0, "a"}, {fx::kTypeId, 0, 0, "b"}}).ok());
    CHECK(stateOf(c, fx::kTypeId, 0) == InstanceState::Running);
    CHECK(c.configuredCount() == 2);
    CHECK(c.instancesFailed() == 1);
    CHECK(world().create_log == std::vector<int>{key(fx::kTypeId, 0)});
}

TEST_CASE("Boot: the factory layout keeps the first loops and only the modules that run in them")
{
    reset();
    const std::array<drivelink::hwcaps::DefaultParam, 1> slow{{{lp::kRealtime, 0}}};
    const std::array<drivelink::hwcaps::DefaultParam, 1> pin{{{act::kPin, 4}}};
    const std::array<drivelink::hwcaps::DefaultInstance, 4> layout{{{defs::kLoopTypeId, 5, core::kNoLoop, "first", slow},
                                                                    {defs::kLoopTypeId, 6, core::kNoLoop, "second", slow},
                                                                    {act::kTypeId, 0, 5, "kept", pin},
                                                                    {act::kTypeId, 1, 6, "dropped", {}}}};
    drivelink::hwcaps::Board board = test_board::kBoard;
    board.default_layout = layout;
    for (const uint8_t loops : {uint8_t{1}, uint8_t{2}}) {
        CAPTURE(loops);
        core_os::KvStore store;
        core::CoreConfig cfg = testConfig();
        cfg.board = &board;
        cfg.max_loops = loops;
        core::Core c(cfg);
        REQUIRE(c.init(kTypes).ok());
        REQUIRE(c.boot(core::prepareBoot(store, board)).ok());
        CHECK_FALSE(c.layoutInvalid());
        CHECK(c.loopCount() == loops);
        CHECK(c.configuredCount() == 2U * loops);
        CHECK(stateOf(c, act::kTypeId, 0) == InstanceState::Running);
        CHECK(getParam(c, act::kTypeId, 0, act::kPin) == 4);
        CHECK((c.findRecord(act::kTypeId, 1) != nullptr) == (loops == 2));
    }
}
