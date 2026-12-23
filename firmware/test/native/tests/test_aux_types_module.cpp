// The aux raw-I/O types end to end in a Core: bus.sim, link.aux,
// actuator.aux_pwm_dir, feedback.aux_quadrature, actuator.aux_servo_pwm and a
// controller.cascade_pid, on one real-time loop. What the simulated aux
// drives and counts is read and set through simChannel()/setSimEncoder().
// Ticks run through Loop::runTick, so the real-time guard covers them; the
// clock is the real one.

#include "doctest.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include "bus_sim.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "core_os/realtime.hpp"
#include "diag_table.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/type_actuator_aux_pwm_dir.hpp"
#include "drivelink/protocol/gen/type_actuator_aux_servo_pwm.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "drivelink/protocol/gen/type_controller_aux_cascade_pid.hpp"
#include "drivelink/protocol/gen/type_controller_cascade_pid.hpp"
#include "drivelink/protocol/gen/type_feedback_aux_quadrature.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"
#include "aux_module_manual.hpp"
#include "mod_aux_link/engine.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_aux_link/types.hpp"
#include "mod_motor/modules.hpp"
#include "pid_binding_check.hpp"
#include "real_clock.hpp"

namespace {

namespace defs = drivelink::protocol::defs;
namespace codes = defs::diag::codes;
namespace la = defs::link_aux;
namespace bs = defs::bus_sim;
namespace lp = defs::loop;
namespace pwm = defs::actuator_aux_pwm_dir;
namespace quad = defs::feedback_aux_quadrature;
namespace srv = defs::actuator_aux_servo_pwm;
namespace aux_pid = defs::controller_aux_cascade_pid;
namespace local_pid = defs::controller_cascade_pid;
using mod_aux_link::LinkState;
using mod_bus::sim::SimChannelState;

constexpr uint8_t kLink = la::kTypeId, kBus = bs::kTypeId, kPwm = pwm::kTypeId, kQuad = quad::kTypeId,
                  kServo = srv::kTypeId, kPid = 0x20;
constexpr float kTwoPi = 6.28318530717958647692F;
// The simulated aux's channels, in start (layout) order.
constexpr uint8_t kMotorCh = 0, kEncoderCh = 1, kServoCh = 2;

/// The stage of the first `code` (an InitFailed) reported, or -1.
int64_t stage(defs::diag::Code code)
{
    for (const auto &r : core_os::native::recordedReports()) {
        if (r.code.source == code.source && r.code.code == code.code) {
            return static_cast<int64_t>(r.arg0);
        }
    }
    return -1;
}

struct Options {
    uint8_t transport = 1; ///< bus.sim: 1 SPI, 2 I2C
    uint8_t servo_pin = 5;
    std::vector<core::ParamPair> pwm_extra{}, quad_extra{}, servo_extra{}, pid_extra{};
    uint32_t motor_node = defs::wiringRef(la::kTypeId, 0); ///< 0: unwired
    bool expect_failed = false; ///< some instance fails start: no command group
    bool closed_loop = false;
    uint8_t extra_encoders = 0; ///< more aux_quadrature instances, 1.., after the layout
};

/// Loop 0 (100 Hz, real-time): bus.sim, link.aux (node 0, or 0x08 on I2C;
/// timeout 200 ms against desktop scheduler delays), the three aux types on
/// pins 1/2, 3/4 and 5, and a cascade_pid on the motor and encoder. A
/// command group carries the controller's duty, velocity and position and
/// the servo's position.
struct Fixture {
    Manual manual;
    core_os::KvStore store;
    core::Core c{[] { core::CoreConfig cfg; cfg.max_instances = 32; return cfg; }()};
    std::array<const core::ModuleType *, 7> types{&mod_bus::sim::kBusSimType, &mod_aux_link::kAuxLinkType,
                                                  mod_aux_link::kAuxTypes[0], mod_aux_link::kAuxTypes[1],
                                                  mod_aux_link::kAuxTypes[2], mod_motor::kTypes[0],
                                                  &mod_aux_link::kAuxCascadePidType};
    uint8_t node_id = 0;
    bool closed_loop = false;

    explicit Fixture(const Options &o = {})
    {
        closed_loop = o.closed_loop;
        node_id = o.transport == 2 ? 0x08 : 0;
        const uint32_t node = defs::wiringRef(kLink, 0);
        std::vector<core::persist::StoredInstance> layout(7);
        const uint8_t type_ids[]{defs::kLoopTypeId, kBus, kLink, kPwm, kQuad, kServo, kPid};
        const char *labels[]{"loop0", "bus", "aux0", "motor", "enc", "servo", "pid"};
        for (size_t i = 0; i < layout.size(); ++i) {
            layout[i].type_id = type_ids[i];
            layout[i].loop = i == 0 ? core::kNoLoop : 0;
            std::snprintf(layout[i].label, sizeof(layout[i].label), "%s", labels[i]);
        }
        layout[0].pairs = {{lp::kRateHz, 100}, {lp::kRealtime, 1}};
        layout[1].pairs = {{bs::kTransport, o.transport}};
        layout[2].pairs = {{la::kBus, defs::wiringRef(kBus, 0)}, {la::kNodeId, node_id}, {la::kTimeoutMs, 200}};
        layout[3].pairs = {{pwm::kNode, o.motor_node}, {pwm::kPwmPin, 1}, {pwm::kDirPin, 2}, {pwm::kUnit, 0}};
        layout[4].pairs = {{quad::kNode, node}, {quad::kPinA, 3}, {quad::kPinB, 4}, {quad::kUnit, 0},
                           {quad::kVelocityCutoff, defs::f32Bits(0.F)}};
        layout[5].pairs = {{srv::kNode, node}, {srv::kPwmPin, o.servo_pin}, {srv::kUnit, 0}, {srv::kLedcTimer, 0}};
        layout[6].pairs = {{1, defs::wiringRef(kPwm, 0)}, {2, defs::wiringRef(kQuad, 0)},
                           {32, defs::f32Bits(.12F)}, {33, defs::f32Bits(.8F)},
                           {48, defs::f32Bits(3.F)}, {49, defs::f32Bits(2.F)}};
        layout[3].pairs.insert(layout[3].pairs.end(), o.pwm_extra.begin(), o.pwm_extra.end());
        layout[4].pairs.insert(layout[4].pairs.end(), o.quad_extra.begin(), o.quad_extra.end());
        layout[5].pairs.insert(layout[5].pairs.end(), o.servo_extra.begin(), o.servo_extra.end());
        layout[6].pairs.insert(layout[6].pairs.end(), o.pid_extra.begin(), o.pid_extra.end());
        for (uint8_t i = 1; i <= o.extra_encoders; ++i) {
            auto &extra = layout.emplace_back(layout[4]);
            extra.instance = i;
            std::snprintf(extra.label, sizeof(extra.label), "enc%u", static_cast<unsigned>(i));
        }
        if (closed_loop) {
            layout.resize(4);
            layout[0].pairs = {{lp::kRateHz, 100}, {lp::kRealtime, o.transport == 1 ? 1U : 0U}};
            layout[3].type_id = aux_pid::kTypeId;
            layout[3].pairs = {{aux_pid::kNode, node}, {aux_pid::kPwmPin, 1}, {aux_pid::kDirPin, 2},
                               {aux_pid::kPinA, 3}, {aux_pid::kPinB, 4}, {aux_pid::kMotorUnit, 0},
                               {aux_pid::kEncoderUnit, 0}, {aux_pid::kVelKp, defs::f32Bits(.5F)}};
        }
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        REQUIRE(c.init(types).ok());
        REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        if (o.expect_failed) {
            REQUIRE(c.start().ok());
            return;
        }
        REQUIRE_FALSE(c.instancesFailed());
        const auto pid = closed_loop ? aux_pid::kTypeId : kPid;
        std::array<core::Ref, 4> inputs{{{pid, 0, 514}, {pid, 0, 512}, {pid, 0, 513}, {kServo, 0, srv::kPositionSp}}};
        REQUIRE(c.groups().stageConfig(core::GroupKind::Command, 0, 0, 1,
                                       std::span(inputs).first(closed_loop ? 3 : 4)).ok());
        c.loop(0).runTick(1);
        REQUIRE(c.groups().complete(core::GroupKind::Command, 0, 0).ok());
        REQUIRE(c.start().ok());
    }

    void tick(unsigned n = 1)
    {
        for (unsigned i = 0; i < n; ++i) {
            c.loop(0).runTick(1);
        }
    }

    bool tickUntil(const std::function<bool()> &done, int max_ticks = 600)
    {
        for (int i = 0; i < max_ticks; ++i) {
            if (done()) {
                return true;
            }
            tick();
        }
        return done();
    }

    /// Tick about every millisecond until `done`: for what the aux times on
    /// the real clock (a reversal's zero period, its watchdog, a settings
    /// round trip), which back-to-back ticks can outrun. The bound is only a
    /// hang guard: a busy desktop can wake a 1 ms sleep 100 ms late, so no
    /// test asserts a latency in real time.
    bool tickUntilFor(const std::function<bool()> &done)
    {
        return real_clock::waitUntil(done, [&] { tick(); });
    }

    LinkState linkState() const { return static_cast<LinkState>(bits(kLink, la::kState)); }
    bool toCyclic() { return tickUntil([&] { return linkState() == LinkState::Cyclic; }); }

    /// Tick for `ms` of real time, about every 5 ms, and at least ms / 5
    /// times: for what must stay the same, which late wakes would otherwise
    /// check over fewer ticks.
    void tickFor(int ms)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        for (int n = 0; n < ms / 5 || std::chrono::steady_clock::now() < until; ++n) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    /// The closed-loop state's age after three back-to-back ticks, and the
    /// real time those ticks took. The state comes from one of their
    /// exchanges, so a fresh state is never older than that time, however
    /// late the scheduler ran them.
    std::pair<uint32_t, int64_t> ageOverTicks(uint8_t type)
    {
        const int64_t before = core_os::nowUs();
        tick(3);
        return {bits(type, defs::controller_aux_cascade_pid::kStateAgeUs), core_os::nowUs() - before};
    }

    /// Bring the link back after a lost link: cyclic, the fault acknowledged.
    void recover()
    {
        REQUIRE(set(kBus, bs::kLossPermille, 0).ok());
        REQUIRE(toCyclic());
        tick(3);
        c.monitor(core_os::nowUs());
        (void)c.acknowledgeFault();
        tick();
    }

    uint32_t bits(uint8_t type, uint16_t id) const
    {
        const auto *r = c.findRecord(type, 0);
        REQUIRE(r != nullptr);
        REQUIRE(r->object != nullptr);
        const auto i = r->itemIndex(id);
        REQUIRE(i != core::detail::kNoItem);
        return core::loadValue(r->desc->items[i].type, r->bindings[i].ptr);
    }
    float f32(uint8_t type, uint16_t id) const { return defs::f32FromBits(bits(type, id)); }
    int32_t count() const { return static_cast<int32_t>(bits(kQuad, quad::kCount)); }

    SimChannelState sim(uint8_t channel) const
    {
        SimChannelState s;
        REQUIRE(mod_bus::sim::simChannel(node_id, channel, s));
        return s;
    }
    /// The motor duty the simulated aux drives now, in [-1, 1].
    float simDuty() const
    {
        const SimChannelState s = sim(kMotorCh);
        const float magnitude = static_cast<float>(s.motor_magnitude) / 32767.F;
        return s.motor_reverse ? -magnitude : magnitude;
    }

    core::Status set(uint8_t type, uint16_t id, uint32_t value)
    {
        const core::SetEntry entry{{type, 0, id}, value};
        uint32_t applied = 0;
        core::PendingSet pending;
        const auto st = c.params().stage({&entry, 1}, {&applied, 1}, pending);
        if (!st.ok()) {
            return st;
        }
        tick();
        return c.params().complete(pending, 0);
    }

    bool send(float duty, float velocity = 0, float position = 0, float servo = 0)
    {
        std::array<uint8_t, 24> bytes{};
        drivelink::protocol::wire::Writer w(bytes.data(), bytes.size());
        w.appendU8(drivelink::protocol::core_wire::kVersion);
        w.appendU8(1);
        w.appendU16Le(0);
        const std::array inputs{duty, velocity, position, servo};
        for (const float value : std::span(inputs).first(closed_loop ? 3 : 4)) {
            w.appendU32Le(defs::f32Bits(value));
        }
        return c.groups().receiveCommand(0, {bytes.data(), w.size()}, core_os::nowUs() + 1);
    }

    /// Arm and drive the motor at `duty` until the aux applies it.
    bool armAndDrive(float duty)
    {
        arm();
        return send(duty) && tickUntilFor([&] { return simDuty() > duty - .01F; });
    }

    void arm()
    {
        const core::Status st = c.arm();
        INFO("arm: result ", static_cast<int>(st.result), " detail ", static_cast<int>(st.detail));
        REQUIRE(st.ok());
        tick();
    }

    core::Instance &instance(uint8_t type) { return *c.findRecord(type, 0)->object; }
};

bool active(defs::diag::Code code, uint8_t instance = 0)
{
    auto &table = core_os::native::diagTable();
    const auto slot = table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) {
        return table.safetyOverflowActive(code, instance);
    }
    return (table.read(slot).state & diag::protocol::kStateActive) != 0;
}

} // namespace

TEST_CASE("aux types: their channels in layout order, cyclic on SPI and I2C, forced until ARM")
{
    for (const uint8_t transport : {uint8_t{1}, uint8_t{2}}) {
        CAPTURE(transport);
        Fixture f(Options{.transport = transport});
        CHECK(f.c.arm().detail == core::Detail::BlocksArm); // LinkDown
        REQUIRE(f.toCyclic());
        f.tick();
        CHECK_FALSE(active(codes::link_aux::kLinkDown));
        CHECK_FALSE(active(codes::actuator_aux_pwm_dir::kConfigRejected));
        CHECK_FALSE(active(codes::feedback_aux_quadrature::kConfigRejected));
        CHECK_FALSE(active(codes::actuator_aux_servo_pwm::kConfigRejected));
        const SimChannelState m = f.sim(kMotorCh), e = f.sim(kEncoderCh), s = f.sim(kServoCh);
        CHECK(m.open);
        CHECK(m.cls == 1U);
        CHECK(e.cls == 2U);
        CHECK(s.cls == 3U);
        CHECK(m.motor_magnitude == 0U);
        CHECK(s.servo_pulse_us == 0U); // stop_pwm while disarmed
        CHECK(f.bits(kPwm, pwm::kForced) == 1U);
        f.arm();
        CHECK(f.bits(kPwm, pwm::kForced) == 0U);
        REQUIRE(f.send(.5F));
        REQUIRE(f.tickUntil([&] { return f.simDuty() > .49F; }, 10));
        CHECK(f.simDuty() == doctest::Approx(.5F).epsilon(.001));
        f.c.disarm();
        f.tick(3);
        CHECK(f.bits(kPwm, pwm::kForced) == 1U);
        CHECK(f.simDuty() == 0.F);
    }
}

TEST_CASE("aux types: the motor's duty cap and its reversal tick reach the aux")
{
    Fixture f(Options{.pwm_extra = {{pwm::kDutyLimit, defs::f32Bits(.4F)}}});
    REQUIRE(f.toCyclic());
    f.arm();
    REQUIRE(f.send(.8F));
    REQUIRE(f.tickUntil([&] { return f.simDuty() > .39F; }, 10));
    CHECK(f.simDuty() == doctest::Approx(.4F).epsilon(.001));
    CHECK(f.f32(kPwm, pwm::kAppliedDuty) == doctest::Approx(.4F));
    // A reversal: one zero tick on DriveLink, then the other sign.
    REQUIRE(f.send(-.8F));
    f.tick();
    CHECK(f.f32(kPwm, pwm::kAppliedDuty) == 0.F);
    REQUIRE(f.send(-.8F));
    f.tick();
    CHECK(f.f32(kPwm, pwm::kAppliedDuty) == doctest::Approx(-.4F));
    // The aux holds the zero for one PWM period on its own clock first.
    REQUIRE(f.tickUntilFor([&] { return f.simDuty() < -.39F; }));
    CHECK(f.sim(kMotorCh).motor_reverse);
    f.c.disarm();
    f.tick();
}

TEST_CASE("aux types: the monitor's stop forces the aux motor and holds until re-ARM")
{
    Fixture f;
    REQUIRE(f.toCyclic());
    REQUIRE(f.armAndDrive(.3F));
    SUBCASE("a direct emergencyStop")
    {
        {
            core_os::RealtimeScope rt(true);
            f.instance(kPwm).emergencyStop();
        }
        // Commands still arrive and the core is armed: the force bit holds.
        REQUIRE(f.send(.3F));
        f.tick(2);
        CHECK(f.simDuty() == 0.F);
        CHECK(f.bits(kPwm, pwm::kForced) == 1U);
        f.c.disarm();
        f.tick();
        REQUIRE(f.armAndDrive(.3F));
    }
    SUBCASE("a stalled loop: the monitor forces it, and the aux's watchdog stops it")
    {
        const auto base = core_os::nowUs();
        f.c.monitor(base);
        {
            core_os::RealtimeScope rt(true);
            f.c.monitor(base + 40000); // 3 periods + 5 ms at 100 Hz: stalled
        }
        CHECK(f.c.armStatus() == core::ArmStatus::Fault);
        CHECK(f.bits(kPwm, pwm::kForced) == 0U); // the loop never ran: only the force bit moved
        // Past the aux's 200 ms watchdog (its timers run at bus.sim's tick)
        // and DriveLink's own timeout: the resumed loop finds the link lost.
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        f.tick();
        CHECK(f.simDuty() == 0.F);
        f.tick(3);
        CHECK(f.simDuty() == 0.F);
        CHECK(f.bits(kPwm, pwm::kForced) == 1U);
        f.c.monitor(core_os::nowUs());
        REQUIRE(f.c.acknowledgeFault().ok());
        REQUIRE(f.tickUntil([&] { return f.linkState() == LinkState::Cyclic && !active(codes::link_aux::kLinkLost); }));
    }
}

TEST_CASE("aux types: servo output and its watchdog fallback reach the aux")
{
    for (const uint32_t mode : {1U, 0U}) { // hold_park, stop_pwm
        CAPTURE(mode);
        Fixture f(Options{.servo_extra = {{srv::kDisarmMode, mode}, {srv::kParkPosition, defs::f32Bits(0.F)}}});
        REQUIRE(f.toCyclic());
        f.tick(3);
        // Disarmed: the park pulse in hold_park, no pulses in stop_pwm.
        CHECK(f.sim(kServoCh).servo_pulse_us == (mode == 1U ? 1500U : 0U));
        f.arm();
        REQUIRE(f.send(0, 0, 0, .5F));
        const auto expected = static_cast<int>(std::lround(1500.0 + .5 / (kTwoPi / 4.0) * 500.0));
        REQUIRE(f.tickUntil([&] { return std::abs(f.sim(kServoCh).servo_pulse_us - expected) <= 1; }, 10));
        // No frame reaches the aux any more: past its 200 ms watchdog it
        // falls back to the park pulse (hold_park) or stops (stop_pwm).
        REQUIRE(f.set(kBus, bs::kLossPermille, 1000).ok());
        const uint16_t fallback = mode == 1U ? 1500U : 0U;
        REQUIRE(f.tickUntilFor([&] { return f.sim(kServoCh).servo_pulse_us == fallback; }));
        // LinkLost disarms DriveLink.
        REQUIRE(f.tickUntilFor([&] { return f.c.armStatus() != core::ArmStatus::Armed; }));
        f.recover();
    }
}

TEST_CASE("aux types: encoder counts with measured timing, lost cycles and an aux reset")
{
    Fixture f(Options{.quad_extra = {{quad::kCountsPerRev, defs::f32Bits(1000.F)}}});
    REQUIRE(f.toCyclic());
    REQUIRE(mod_bus::sim::setSimEncoder(f.node_id, kEncoderCh, 250));
    REQUIRE(f.tickUntil([&] { return f.count() == 250; }, 10));
    CHECK(f.f32(kQuad, quad::kPosition) == doctest::Approx(.25F * kTwoPi));
    CHECK_FALSE(active(codes::feedback_aux_quadrature::kReadFailed));

    // Lost cycles keep the count and raise nothing.
    REQUIRE(f.set(kBus, bs::kLossPermille, 200).ok());
    const uint32_t lost = f.bits(kLink, la::kLostCycles);
    REQUIRE(mod_bus::sim::setSimEncoder(f.node_id, kEncoderCh, 300));
    REQUIRE(f.tickUntil([&] { return f.count() == 300; }, 40));
    f.tick(20);
    CHECK(f.bits(kLink, la::kLostCycles) > lost);
    CHECK(std::isfinite(f.f32(kQuad, quad::kVelocity)));
    CHECK_FALSE(active(codes::feedback_aux_quadrature::kReadFailed));
    REQUIRE(f.set(kBus, bs::kLossPermille, 0).ok());

    // The aux vanishes and comes back freshly booted, its count at 0: the
    // count continues from 300.
    REQUIRE(f.set(kBus, bs::kPresentMask, 0).ok());
    f.tick(3);
    REQUIRE(f.set(kBus, bs::kPresentMask, 0xFFFF).ok());
    REQUIRE(f.tickUntil([&] { return f.bits(kLink, la::kResetCount) == 1U; }, 50));
    REQUIRE(f.toCyclic());
    f.tick(3);
    CHECK(f.count() == 300);
    CHECK(f.sim(kEncoderCh).encoder_count == 0);
    REQUIRE(mod_bus::sim::setSimEncoder(f.node_id, kEncoderCh, 100));
    REQUIRE(f.tickUntil([&] { return f.count() == 400; }, 10));
    CHECK(f.f32(kQuad, quad::kPosition) == doctest::Approx(.4F * kTwoPi));
}

TEST_CASE("aux types: a channel the aux refuses raises ConfigRejected and blocks ARM")
{
    Fixture f(Options{.servo_pin = 30}); // bus.sim's board has GPIO 1..18
    REQUIRE(f.tickUntil([&] { return f.bits(kLink, la::kLastRefusal) != 0U; }));
    f.tick();
    CHECK(active(codes::actuator_aux_servo_pwm::kConfigRejected));
    CHECK_FALSE(active(codes::actuator_aux_pwm_dir::kConfigRejected));
    CHECK(active(codes::link_aux::kLinkDown));
    CHECK((f.bits(kLink, la::kLastRefusal) >> 8U) == mod_aux_link::refusal::kChannel);
    CHECK(f.c.arm().detail == core::Detail::BlocksArm);
    f.tick(200); // held down and refused again: never cyclic
    CHECK(f.linkState() != LinkState::Cyclic);
    CHECK(active(codes::actuator_aux_servo_pwm::kConfigRejected));
}

TEST_CASE("aux types: the drive settings reach the aux's pins, live and from a saved layout")
{
    using drivelink::hwcaps::DriveLevel;
    using Drives = std::array<uint8_t, 2>;
    constexpr auto kLow = static_cast<uint8_t>(DriveLevel::Low);
    constexpr auto kMedium = static_cast<uint8_t>(DriveLevel::Medium);
    constexpr auto kHigh = static_cast<uint8_t>(DriveLevel::High);
    SUBCASE("a motor and a servo")
    {
        Fixture f(Options{.servo_extra = {{srv::kPwmPinDrive, kLow}}});
        REQUIRE(f.toCyclic());
        CHECK(f.sim(kMotorCh).drives == Drives{kMedium, kMedium}); // a layout without the settings: auto
        CHECK(f.sim(kServoCh).drives[0] == kLow);
        REQUIRE(f.set(kPwm, pwm::kDirPinDrive, kHigh).ok());
        REQUIRE(f.set(kServo, srv::kPwmPinDrive, kHigh).ok());
        CHECK(f.linkState() != LinkState::Cyclic);
        REQUIRE(f.toCyclic());
        CHECK(f.sim(kMotorCh).drives == Drives{kMedium, kHigh});
        CHECK(f.sim(kServoCh).drives[0] == kHigh);
        CHECK_FALSE(active(codes::link_aux::kDriveNotApplied));
    }
    SUBCASE("a closed loop on the aux")
    {
        Fixture f(Options{.closed_loop = true});
        REQUIRE(f.toCyclic());
        CHECK(f.sim(0).drives == Drives{kMedium, kMedium});
        REQUIRE(f.set(aux_pid::kTypeId, aux_pid::kPwmPinDrive, kLow).ok());
        REQUIRE(f.toCyclic());
        CHECK(f.sim(0).drives == Drives{kLow, kMedium});
    }
}

TEST_CASE("aux types: a level the aux's pin lacks raises ConfigRejected until it is changed")
{
    constexpr auto kHigh = static_cast<uint32_t>(drivelink::hwcaps::DriveLevel::High);
    constexpr auto kVeryHigh = static_cast<uint32_t>(drivelink::hwcaps::DriveLevel::VeryHigh);
    Fixture f(Options{.servo_pin = mod_bus::sim::kWeakPin, .servo_extra = {{srv::kPwmPinDrive, kVeryHigh}}});
    REQUIRE(f.tickUntil([&] { return f.bits(kLink, la::kLastRefusal) != 0U; }));
    f.tick();
    CHECK(active(codes::actuator_aux_servo_pwm::kConfigRejected));
    CHECK_FALSE(active(codes::actuator_aux_pwm_dir::kConfigRejected));
    CHECK_FALSE(active(codes::link_aux::kDriveNotApplied));
    CHECK(f.c.arm().detail == core::Detail::BlocksArm);
    REQUIRE(f.set(kServo, srv::kPwmPinDrive, kHigh).ok());
    REQUIRE(f.toCyclic());
    f.tick();
    CHECK_FALSE(active(codes::actuator_aux_servo_pwm::kConfigRejected));
}

TEST_CASE("aux types: a channel past the node's 16 fails start with stage 3")
{
    // Motor, encoder and servo take channels 0..2, then 13 encoders fit.
    Fixture f(Options{.expect_failed = true, .extra_encoders = 14});
    CHECK(f.c.instancesFailed() == 1);
    CHECK(stage(codes::feedback_aux_quadrature::kInitFailed) == 3);
    CHECK(f.c.findRecord(kQuad, 13)->state == core::InstanceState::Running);
    CHECK(f.c.findRecord(kQuad, 14)->state == core::InstanceState::Failed);
}

TEST_CASE("aux types: an unwired node or an unset pin fails start with its stage")
{
    Fixture f(Options{.servo_pin = defs::kNoGpio, .motor_node = 0, .expect_failed = true});
    CHECK(stage(codes::actuator_aux_servo_pwm::kInitFailed) == 1);
    CHECK(stage(codes::actuator_aux_pwm_dir::kInitFailed) == 2);
    CHECK(f.c.findRecord(kQuad, 0)->state == core::InstanceState::Running);
    // The node runs with the encoder's channel alone.
    REQUIRE(f.toCyclic());
    f.tick(2);
    CHECK(f.sim(kMotorCh).cls == 2U); // channel 0 is the encoder now
}

TEST_CASE("aux types: cascade_pid closes a velocity loop through the aux on a plant")
{
    Fixture f(Options{.quad_extra = {{quad::kCountsPerRev, defs::f32Bits(1440.F)}}});
    REQUIRE(f.toCyclic());
    REQUIRE(f.set(kPid, 16, 1).ok()); // velocity mode
    f.arm();
    // A first-order motor on the real clock: 10 rad/s per unit duty, tau 0.1 s.
    // The plant advances to now with the duty the aux drove since the last
    // tick, and the encoder is set just before the tick's exchange samples
    // it, so a late wake-up leaves no gap between the count and its sample
    // time. At least 250 ticks: a loaded desktop runs fewer in 2.5 s.
    double velocity = 0, position = 0;
    int64_t last = core_os::nowUs();
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    for (int n = 0; n < 250 || std::chrono::steady_clock::now() < until; ++n) {
        const int64_t now = core_os::nowUs();
        const double dt = static_cast<double>(now - last) * 1e-6;
        last = now;
        velocity += (10.0 * f.simDuty() - velocity) * std::min(dt / .1, 1.0);
        position += velocity * dt;
        REQUIRE(mod_bus::sim::setSimEncoder(f.node_id, kEncoderCh,
                                            static_cast<int32_t>(std::lround(position * 1440.0 / kTwoPi))));
        REQUIRE(f.send(0, 2.F));
        f.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(velocity == doctest::Approx(2).epsilon(.15));
    CHECK(f.f32(kQuad, quad::kVelocity) == doctest::Approx(2).epsilon(.2));
    f.c.disarm();
    f.tick();
    CHECK(f.simDuty() == 0.F);
}

TEST_CASE("aux cascade: the shared controller descriptors agree")
{
    CHECK(aux_pid::kDesc.emergency_stop);
    CHECK(defs::runsIn(aux_pid::kDesc, defs::LoopClass::Realtime));
    CHECK(defs::runsIn(aux_pid::kDesc, defs::LoopClass::NonRealtime));
    for (const auto &local : local_pid::kDesc.items) {
        if (local.ref) {
            continue;
        }
        CAPTURE(local.name);
        const auto *aux = defs::findItem(aux_pid::kDesc, local.id);
        REQUIRE(aux != nullptr);
        CHECK(std::string_view(aux->name) == local.name);
        CHECK(std::string_view(aux->unit) == local.unit);
        CHECK(aux->kind == local.kind);
        CHECK(aux->type == local.type);
        CHECK(aux->flags == local.flags);
        CHECK(aux->has_min == local.has_min);
        CHECK(aux->has_max == local.has_max);
        CHECK(aux->min_bits == local.min_bits);
        CHECK(aux->max_bits == local.max_bits);
        CHECK(aux->default_bits == local.default_bits);
        CHECK(aux->runs_in == local.runs_in);
        REQUIRE(aux->enum_values.size() == local.enum_values.size());
        for (size_t i = 0; i < local.enum_values.size(); ++i) {
            CHECK(aux->enum_values[i].value == local.enum_values[i].value);
            CHECK(std::string_view(aux->enum_values[i].name) == local.enum_values[i].name);
        }
    }
}

TEST_CASE("aux cascade: fresh receipts, gain acknowledgement and a live disarmed layout change")
{
    for (const uint8_t transport : {uint8_t{1}, uint8_t{2}}) {
        CAPTURE(transport);
        Fixture f(Options{.transport = transport, .closed_loop = true});
        constexpr auto type = aux_pid::kTypeId;
        const auto ready = [&] { return f.bits(type, aux_pid::kParamsPending) == 0U; };
        CHECK_FALSE(ready());
        REQUIRE(f.tickUntilFor(ready));
        CHECK(f.sim(kMotorCh).cls == static_cast<uint8_t>(mod_aux_link::link::ChannelClass::ClosedLoop));
        const auto [age_us, ticks_us] = f.ageOverTicks(type);
        CHECK(age_us <= ticks_us); // a fresh receipt

        f.arm();
        REQUIRE(f.send(.3F, 1.F));
        REQUIRE(f.tickUntilFor([&] { return f.simDuty() > .29F; }));
        REQUIRE(f.set(type, aux_pid::kMode, 1U).ok());
        REQUIRE(f.tickUntilFor([&] { return f.bits(type, aux_pid::kWaitingForCommand) == 1U; }));
        CHECK(f.f32(type, aux_pid::kVelocityTarget) == 0.F);
        REQUIRE(f.send(0.F, 1.F));
        REQUIRE(f.tickUntilFor([&] { return f.f32(type, aux_pid::kVelocityTarget) == 1.F; }));
        CHECK(f.f32(type, aux_pid::kVelPTerm) == 0.F); // basic telemetry
        REQUIRE(f.set(type, aux_pid::kVelKp, defs::f32Bits(.25F)).ok());
        CHECK_FALSE(ready());
        REQUIRE(f.tickUntilFor(ready));
        CHECK_FALSE(f.set(type, aux_pid::kTelemetry, 1U).ok());

        f.c.disarm();
        f.tick();
        REQUIRE(f.set(type, aux_pid::kTelemetry, 1U).ok());
        REQUIRE(f.set(type, aux_pid::kControlHz, 500U).ok());
        CHECK_FALSE(ready());
        REQUIRE(f.tickUntilFor(ready));
        f.arm();
        f.tickFor(25);
        CHECK(f.simDuty() == 0.F);
        REQUIRE(f.send(0.F, 1.F));
        REQUIRE(f.tickUntilFor([&] { return f.f32(type, aux_pid::kVelPTerm) == .25F; }));
    }
}

TEST_CASE("aux cascade: each gain and telemetry signal is bound to its own field")
{
    constexpr auto type = aux_pid::kTypeId;
    Fixture f(Options{.closed_loop = true});
    const auto check = [&](uint16_t gains, uint16_t telemetry) {
        const auto *g = static_cast<const mod_aux_link::link::ClosedLoopGains *>(
            pid_binding::storage(f.c, type, gains));
        const auto *t = static_cast<const mod_aux_link::link::PidTelemetry *>(
            pid_binding::storage(f.c, type, telemetry));
        pid_binding::check(f.c, type, gains, {&g->kp, &g->ki, &g->kd, &g->d_cutoff});
        pid_binding::check(f.c, type, telemetry, {&t->error, &t->p_term, &t->i_term, &t->d_term, &t->integrator});
    };
    check(aux_pid::kVelKp, aux_pid::kVelError);
    check(aux_pid::kPosKp, aux_pid::kPosError);

    // Which fields are velocity's and which are position's shows in a step.
    REQUIRE(f.set(type, aux_pid::kTelemetry, 1U).ok()); // full
    REQUIRE(f.set(type, aux_pid::kMode, 2U).ok());      // position
    REQUIRE(f.set(type, aux_pid::kVelKp, defs::f32Bits(.25F)).ok());
    REQUIRE(f.set(type, aux_pid::kPosKp, defs::f32Bits(2.F)).ok());
    REQUIRE(f.tickUntilFor([&] { return f.bits(type, aux_pid::kParamsPending) == 0U; }));
    f.arm();
    f.tickFor(25);
    REQUIRE(f.send(0.F, 0.F, 1.5F)); // the encoder stays at 0
    REQUIRE(f.tickUntilFor([&] { return f.f32(type, aux_pid::kPosError) == 1.5F; }));
    CHECK(f.f32(type, aux_pid::kPosPTerm) == doctest::Approx(3.F));
    CHECK(f.f32(type, aux_pid::kVelError) == doctest::Approx(f.f32(type, aux_pid::kVelocityTarget)));
    CHECK(f.f32(type, aux_pid::kVelPTerm) == doctest::Approx(.25F * f.f32(type, aux_pid::kVelError)));
    CHECK(f.f32(type, aux_pid::kVelITerm) == f.f32(type, aux_pid::kVelIntegrator));
    CHECK(f.f32(type, aux_pid::kPosITerm) == f.f32(type, aux_pid::kPosIntegrator));
}

TEST_CASE("aux cascade: the core watchdog sets force before the loop runs")
{
    Fixture f(Options{.closed_loop = true});
    REQUIRE(f.toCyclic());
    REQUIRE(f.armAndDrive(.3F));
    const auto now = core_os::nowUs();
    f.c.monitor(now);
    f.c.monitor(now + 250000);
    CHECK(f.c.armStatus() == core::ArmStatus::Fault);

    // Run only the node's exchange, with its still-armed generation. The core
    // loop has yet to observe the disarm. Only the emergency callback can set force.
    auto *node = static_cast<mod_aux_link::Node *>(f.instance(kLink).queryInterface(mod_aux_link::kNodeInterface));
    REQUIRE(node != nullptr);
    node->engine().poll(now);
    node->engine().startExchange(now);
    CHECK(f.simDuty() == 0.F);
}
