// The production CoreLink around the services it hands commands to: its bounded command queue,
// replies and events while the link is congested, the status stream, and the reboot after a reply.
// An ARM that a DISARM overtook in the queue is in test_core_safety.cpp.

#include "doctest.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "core/command_service.hpp"
#include "core/core.hpp"
#include "core/core_link.hpp"
#include "core/persistence.hpp"
#include "core_link_rig.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_actuator_mock.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include "mod_mock/modules.hpp"
#include "module_test_support.hpp"

using namespace core_link_test;

namespace {

namespace codes = defs::diag::codes;
namespace msg = defs::msg;
namespace mock = defs::actuator_mock;
using core::Detail;
using core::Result;
using core::Status;
using defs::SystemOp;

constexpr core::Ref kMockInput{mock::kTypeId, 0, 512};

/// Thrown by the reboot handler: on a device core_os::reboot() doesn't return.
struct Rebooted {};

/// One status frame, field by field (docs/protocol/core.md).
struct StatusFrame {
    uint16_t counter = 0;
    uint64_t time_us = 0;
    uint8_t arm = 0, flags = 0, errors = 0, load0 = 0, load1 = 0, reason = 0;
    std::vector<uint8_t> loops;
};

/// A core with a mock motor on loop 0, and the production CoreLink on a native Link.
struct Rig : module_test::CoreRig {
    Transport *io = nullptr;
    std::unique_ptr<drivelink::link::Link> link;
    std::unique_ptr<core::CoreLink> core_link;

    explicit Rig(uint32_t retry_ms = 200, bool safe_mode = false)
    {
        if (safe_mode) {
            core_os::storeCrashCount(3);
            core_os::native::setResetWasCrash(true);
        }
        const std::array<core::persist::StoredInstance, 2> layout{
            {module_test::storedLoop(1000, true), {mock::kTypeId, 0, 0, "motor", {}}}};
        module_test::boot(c, store, mod_mock::kTypes, layout);
        if (!safe_mode) { module_test::commandGroup(c, {&kMockInput, 1}); }
        REQUIRE(c.start().ok());
        core_os::native::setRebootHandler([](void *) { throw Rebooted{}; }, nullptr);
        g_active_errors.store(0);
        auto owned = std::make_unique<Transport>();
        io = owned.get();
        link = std::make_unique<drivelink::link::Link>(std::move(owned), linkConfig(retry_ms));
        REQUIRE(link->isValid());
        core_link = std::make_unique<core::CoreLink>(c, *link);
        REQUIRE(core_link->isValid());
        run(); // the first status, so that it stands in no test's way
        REQUIRE(io->next(msg::kStatusStream));
    }
    ~Rig()
    {
        io->block(false);
        core_link.reset();
        link.reset();
        core_os::native::setRebootHandler(nullptr, nullptr);
        g_active_errors.store(0);
    }

    /// One pass of the command task. Throws Rebooted out of a reboot.
    static void run()
    {
        const bool ran = core_os::native::runManualTask("core_cfg");
        REQUIRE(ran);
    }
    void request(SystemOp op, uint8_t seq) const { io->send(msg::kCoreCommand, systemRequest(op, seq)); }
    /// Send `op` and wait until the link's RX worker has queued it: DISARM is answered there.
    void queued(SystemOp op, uint8_t seq) const
    {
        request(op, seq);
        io->send(msg::kDisarm, systemRequest(SystemOp::Disarm, 0));
        REQUIRE(io->response(0));
    }
    /// Take every command buffer of the link; the transport must be blocked. The TX worker gives the buffer
    /// of the last frame back a moment after that frame is out.
    void fillCommandBuffers() const
    {
        const std::array<uint8_t, 1> byte{0xEE};
        const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        size_t taken = 0;
        while (taken < linkConfig().command_depth && std::chrono::steady_clock::now() < give_up) {
            if (link->sendEvent(msg::kDiagEvent, byte.data(), byte.size()) == drivelink::link::Result::Ok) { ++taken; }
            else { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        }
        REQUIRE(taken == linkConfig().command_depth);
    }
    /// The status a second later than the last one.
    StatusFrame status() const
    {
        core_os::native::skipTime(1'000'000);
        run();
        const auto frame = io->next(msg::kStatusStream);
        REQUIRE(frame);
        drivelink::protocol::wire::Reader r(frame->data(), frame->size());
        StatusFrame s;
        CHECK(r.readU8() == cw::kVersion);
        CHECK(r.readU8() == 0);
        s.counter = r.readU16Le();
        s.time_us = r.readU64Le();
        s.arm = r.readU8();
        s.flags = r.readU8();
        s.errors = r.readU8();
        s.load0 = r.readU8();
        s.load1 = r.readU8();
        for (uint8_t left = r.readU8(); left > 0; --left) {
            s.loops.push_back(r.readU8());
            (void)r.readU32Le();
        }
        s.reason = r.readU8();
        CHECK(r.done());
        return s;
    }
    /// Arm, and start a step on the mock's input that runs until it is stopped.
    uint32_t startTestgen()
    {
        arm();
        uint32_t run = 0;
        const core::TestgenConfig step{.loop = 0, .target = kMockInput, .amplitude = 0.5F, .repeat = 0};
        finishTestgen(c.testgen().stageStart(step, run));
        return run;
    }
    /// Let the loop take a staged start or stop.
    void finishTestgen(const Status &staged)
    {
        REQUIRE(staged.ok());
        tick();
        REQUIRE(c.testgen().complete(0, 0).ok());
    }
    static uint64_t dropped() { return core_os::native::counterTotal(codes::core::kResponseDropped); }
};

} // namespace

TEST_CASE("CoreLink answers a command that its full queue refuses")
{
    Rig rig;
    constexpr uint8_t kDepth = core::platform::kCommandQueueDepth;
    for (uint8_t seq = 1; seq <= kDepth + 2; ++seq) { rig.request(SystemOp::GetInfo, seq); }
    const Status refused = Status::fail(Result::Busy, Detail::StagingBusy);
    CHECK(responds(rig.io->response(kDepth + 1), refused));
    CHECK(responds(rig.io->response(kDepth + 2), refused));
    CHECK(core_os::native::counterTotal(codes::core::kCommandDropped) == 2);
    // A DISARM needs no place in the queue, as a frame of its own or as an ordinary command.
    rig.io->send(msg::kDisarm, systemRequest(SystemOp::Disarm, 20));
    rig.request(SystemOp::Disarm, 21);
    CHECK(responds(rig.io->response(20), Status::success()));
    CHECK(responds(rig.io->response(21), Status::success()));
    // The queued ones run in order, one in each pass.
    for (uint8_t seq = 1; seq <= kDepth; ++seq) {
        CHECK_FALSE(rig.io->response(seq, std::chrono::milliseconds(0)));
        Rig::run();
        CHECK(responds(rig.io->response(seq), Status::success()));
    }
}

TEST_CASE("CoreLink cancels an ARM that a DISARM sent as an ordinary command overtook")
{
    Rig rig;
    rig.request(SystemOp::Arm, 1);
    rig.request(SystemOp::Disarm, 2);
    REQUIRE(responds(rig.io->response(2), Status::success()));
    Rig::run();
    CHECK(responds(rig.io->response(1), Status::fail(Result::Busy, Detail::DisarmRaced)));
    CHECK(rig.c.armStatus() == core::ArmStatus::Disarmed);
}

TEST_CASE("CoreLink runs no queued command of a closed connection")
{
    Rig rig;
    rig.queued(SystemOp::Arm, 1);
    rig.io->lose();
    const auto before = Rig::dropped();
    Rig::run();
    CHECK(rig.c.armStatus() == core::ArmStatus::Disarmed);
    CHECK_FALSE(rig.io->response(1, std::chrono::milliseconds(0)));
    CHECK(Rig::dropped() == before + 1);
}

TEST_CASE("CoreLink sends a reply once the congested link has a buffer again")
{
    Rig rig(60'000);
    rig.queued(SystemOp::GetInfo, 1);
    rig.io->block(true);
    rig.fillCommandBuffers();
    const auto before = Rig::dropped();
    rig.io->blockForTries(4); // the check before the command runs, then three attempts to reply
    Rig::run();
    CHECK(responds(rig.io->response(1), Status::success()));
    CHECK(Rig::dropped() == before);
}

TEST_CASE("CoreLink gives up a reply that the congested link never takes, and counts it")
{
    Rig rig(60'000);
    rig.queued(SystemOp::Reboot, 1);
    rig.io->block(true);
    rig.fillCommandBuffers();
    const auto before = Rig::dropped();
    Rig::run(); // a reboot whose reply was dropped would throw here
    CHECK(Rig::dropped() == before + 1);
    CHECK(core_os::native::rebootCount() == 0);
    // The next command isn't affected.
    rig.io->block(false);
    REQUIRE(rig.link->waitTxIdle(10'000) == drivelink::link::Result::Ok); // the answer to a DISARM isn't retried
    rig.queued(SystemOp::GetInfo, 2);
    Rig::run();
    CHECK(responds(rig.io->response(2), Status::success()));
}

TEST_CASE("CoreLink's status carries each condition in its own flag")
{
    Rig rig;
    const auto first = rig.status();
    CHECK(first.arm == static_cast<uint8_t>(core::ArmStatus::Disarmed));
    CHECK(first.flags == 0);
    CHECK(first.errors == 0);
    CHECK(first.load0 == kCpuLoad[0]);
    CHECK(first.load1 == kCpuLoad[1]);
    CHECK(first.loops == std::vector<uint8_t>{0});

    SUBCASE("the counter, the time and the active errors")
    {
        g_active_errors.store(3);
        const auto second = rig.status();
        CHECK(second.counter == static_cast<uint16_t>(first.counter + 1));
        CHECK(second.time_us >= first.time_us + 1'000'000);
        CHECK(second.errors == 3);
    }
    SUBCASE("a condition that blocks ARM, and the fault that it leaves")
    {
        core_os::raiseDiag(codes::actuator_mock::kFaultInjected, 0);
        const auto active = rig.status();
        CHECK(active.arm == static_cast<uint8_t>(core::ArmStatus::Fault));
        CHECK(active.flags == (1U | 2U));
        CHECK(active.reason == static_cast<uint8_t>(core::DisarmReason::Fault));
        core_os::clearDiag(codes::actuator_mock::kFaultInjected, 0);
        CHECK(rig.status().flags == 1U);
    }
    SUBCASE("a setting that waits for a reboot")
    {
        const core::SetEntry loops{{defs::kSystemTypeId, 0, defs::system::kLimitsLoops}, 6};
        uint32_t applied = 0;
        REQUIRE(rig.c.params().set({&loops, 1}, {&applied, 1}).result == Result::PendingReboot);
        CHECK((rig.status().flags & 4U) != 0);
        REQUIRE(rig.c.save().ok()); // saved, but not running yet
        CHECK(rig.status().flags == 4U);
    }
    SUBCASE("a change that isn't saved")
    {
        REQUIRE(module_test::setNow(rig.c, {{{mock::kTypeId, 0, mock::kGain}, defs::f32Bits(2.0F)}}).ok());
        CHECK(rig.status().flags == 8U);
        REQUIRE(rig.c.save().ok());
        CHECK(rig.status().flags == 0);
    }
    SUBCASE("the test generator")
    {
        (void)rig.startTestgen();
        const auto running = rig.status();
        CHECK(running.arm == static_cast<uint8_t>(core::ArmStatus::Armed));
        CHECK(running.flags == 16U);
    }
    SUBCASE("the capture's state")
    {
        REQUIRE(rig.c.capture().configure(0, 1, 2, 0, {}, {&kMockInput, 1}).ok());
        REQUIRE(rig.c.capture().arm().ok());
        CHECK(rig.status().flags == static_cast<uint8_t>(core::CaptureState::Armed) << 6U);
        REQUIRE(rig.c.capture().abort().ok());
        CHECK(rig.status().flags == 0);
    }
}

TEST_CASE("CoreLink's status reports safe mode, which has no loops")
{
    Rig rig(200, true);
    REQUIRE(rig.c.safeMode());
    const auto status = rig.status();
    CHECK((status.flags & 32U) != 0);
    CHECK(status.loops.empty());
}

TEST_CASE("CoreLink sends the end of a capture and of a test generator run, once each")
{
    Rig rig(60'000);
    const auto event = [&](defs::CoreEvent kind) {
        const auto frame = rig.io->next(msg::kCoreEvent);
        REQUIRE(frame);
        CHECK((*frame)[0] == cw::kVersion);
        CHECK((*frame)[1] == static_cast<uint8_t>(kind));
        CHECK_FALSE(rig.io->next(msg::kCoreEvent, std::chrono::milliseconds(0)));
        return *frame;
    };
    REQUIRE(rig.c.capture().configure(0, 1, 2, 0, {}, {&kMockInput, 1}).ok());
    REQUIRE(rig.c.capture().arm().ok());
    REQUIRE(rig.c.capture().trigger().ok());
    rig.tick(4);
    // A congested link delays the event, as it does a reply.
    rig.io->block(true);
    rig.fillCommandBuffers();
    const auto before = Rig::dropped();
    rig.io->blockForTries(3);
    Rig::run();
    CHECK(event(defs::CoreEvent::CaptureDone).size() == core::kCaptureDoneEventBytes);
    CHECK(Rig::dropped() == before);

    const uint32_t run = rig.startTestgen();
    rig.finishTestgen(rig.c.testgen().stageStop(0));
    Rig::run();
    const auto done = event(defs::CoreEvent::TestgenDone);
    CHECK(done[2] == 0); // the loop
    CHECK(done[3] == run);
    Rig::run();
    CHECK_FALSE(rig.io->next(msg::kCoreEvent, std::chrono::milliseconds(0)));
}

TEST_CASE("CoreLink reboots only after its reply has reached the host")
{
    Rig rig;
    SUBCASE("delivered")
    {
        rig.queued(SystemOp::Reboot, 1);
        CHECK_THROWS_AS(Rig::run(), Rebooted);
        CHECK(responds(rig.io->response(1), Status::success()));
        CHECK(core_os::native::rebootCount() == 1);
    }
    SUBCASE("the transport doesn't get it out in time")
    {
        rig.io->failDrain(drivelink::link::Result::Timeout);
        rig.queued(SystemOp::Reboot, 1);
        Rig::run();
        CHECK(core_os::native::rebootCount() == 0);
    }
    SUBCASE("refused while armed")
    {
        rig.arm();
        rig.request(SystemOp::Reboot, 2);
        std::optional<Payload> refused;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!refused && std::chrono::steady_clock::now() < deadline) {
            Rig::run();
            refused = rig.io->response(2, std::chrono::milliseconds(1));
        }
        CHECK(responds(refused, Status::fail(Result::Armed, Detail::LockedWhileArmed)));
        CHECK(core_os::native::rebootCount() == 0);
    }
}

TEST_CASE("CoreLink reboots at the end of a link trial that nobody confirmed")
{
    module_test::Manual manual;
    core_os::KvStore store;
    {
        core::Core first{core::CoreConfig{}};
        const std::array<core::persist::StoredInstance, 1> layout{module_test::storedLoop(1000, true)};
        module_test::boot(first, store, mod_mock::kTypes, layout);
        const core::SetEntry baud{{defs::kSystemTypeId, 0, defs::system::kLinkBaud}, 2};
        uint32_t applied = 0;
        REQUIRE(first.params().set({&baud, 1}, {&applied, 1}).result == Result::PendingReboot);
        REQUIRE(first.save().ok());
    }
    core::Core c{core::CoreConfig{}};
    module_test::boot(c, store, mod_mock::kTypes);
    REQUIRE(c.start().ok());
    REQUIRE(c.link().trialActive());
    auto owned = std::make_unique<Transport>();
    drivelink::link::Link link(std::move(owned), linkConfig());
    core::CoreLink core_link(c, link);
    REQUIRE(core_link.isValid());
    core_os::native::setRebootHandler([](void *) { throw Rebooted{}; }, nullptr);
    Rig::run();
    core_os::native::skipTime(31'000'000); // past the trial of a changed rate
    Rig::run();                            // reports it
    CHECK(core_os::native::rebootCount() == 0);
    core_os::native::skipTime(1'000'000);
    CHECK_THROWS_AS(Rig::run(), Rebooted);
    core_os::native::setRebootHandler(nullptr, nullptr);
}

TEST_CASE("A wrapper stands around the periodic task of its name only")
{
    module_test::Manual manual;
    struct Calls { int wrapped = 0, body = 0, other = 0; } calls;
    core_os::native::wrapPeriodicTask("wrapped", [](void *ctx, core_os::TickFn body, void *body_ctx, uint32_t elapsed) {
        ++static_cast<Calls *>(ctx)->wrapped;
        body(body_ctx, elapsed);
    }, &calls);
    core_os::PeriodicTask task;
    core_os::PeriodicTask other;
    REQUIRE(task.start("wrapped", 4096, 1, 0, 1000, [](void *ctx, uint32_t n) { static_cast<Calls *>(ctx)->body += static_cast<int>(n); }, &calls) == core_os::kOk);
    REQUIRE(other.start("other", 4096, 1, 0, 1000, [](void *ctx, uint32_t) { ++static_cast<Calls *>(ctx)->other; }, &calls) == core_os::kOk);
    core_os::native::wrapPeriodicTask(nullptr, nullptr, nullptr); // later starts only
    REQUIRE(core_os::native::runManualTask("wrapped", 3));
    REQUIRE(core_os::native::runManualTask("other"));
    CHECK(calls.wrapped == 1);
    CHECK(calls.body == 3);
    CHECK(calls.other == 1);
}
