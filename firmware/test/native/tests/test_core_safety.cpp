#include "doctest.h"
#include "core/core.hpp"
#include "core/command_service.hpp"
#include "core/core_link.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_realtime.hpp"
#include "core_os/native_task.hpp"
#include "core_link_platform_config.hpp"
#include "core_os/realtime.hpp"
#include "diag_observer.hpp"
#include "diag_table.hpp"
#include "mod_mock/modules.hpp"
#include "module_test_support.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/scanner.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include "drivelink/protocol/gen/type_actuator_mock.hpp"
#include "type_fixture_estop.hpp"
#include "type_fixture_sensor.hpp"
#include "rtos_sync.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace {
namespace defs = drivelink::protocol::defs;
namespace cw = drivelink::protocol::core_wire;
namespace codes = defs::diag::codes;
// The emergency list beyond actuators: fixture.estop sets `emergency_stop`,
// fixture.sensor doesn't. Each counts its emergencyStop() calls.
std::atomic<int> g_estop_stops{0}, g_sensor_stops{0};
// What fixture.estop's emergencyStop() runs, inside the monitor's stop gate.
std::function<void()> g_in_estop;
class EstopModule final : public core::Instance {
public:
    bool start(core::InstanceContext &ctx) override { return ctx.bindSignal(drivelink::protocol::defs::fixture_estop::kStops, &stops); }
    void tick(const core::TickContext &) override { stops = static_cast<uint32_t>(g_estop_stops.load()); }
    void emergencyStop() override {
        g_estop_stops.fetch_add(1);
        if (g_in_estop) { g_in_estop(); }
    }
    uint32_t stops = 0;
};
class CountingSensor final : public core::Instance {
public:
    bool start(core::InstanceContext &ctx) override { return ctx.bindSignal(drivelink::protocol::defs::fixture_sensor::kValue, &value); }
    void tick(const core::TickContext &) override {}
    void emergencyStop() override { g_sensor_stops.fetch_add(1); }
    float value = 0;
};
const core::ModuleType kEstopType{drivelink::protocol::defs::fixture_estop::kDesc,
                                  [](const core::InstanceConfig &) -> core::Instance * { return new EstopModule; }};
const core::ModuleType kCountingSensorType{drivelink::protocol::defs::fixture_sensor::kDesc,
                                           [](const core::InstanceConfig &) -> core::Instance * { return new CountingSensor; }};
const std::array<const core::ModuleType *, 5> kTypesWithEstop{mod_mock::kTypes[0], mod_mock::kTypes[1], mod_mock::kTypes[2],
                                                              &kEstopType, &kCountingSensorType};

struct Safety : module_test::CoreRig {
    /// `estop`: also a fixture.estop on the control loop and a fixture.sensor
    /// on the background loop.
    Safety(bool command = true, core::CoreConfig config = {}, bool estop = false) : CoreRig(nullptr, config) {
        const std::array<core::persist::StoredInstance, 5> layout{{
            {defs::kLoopTypeId, 0, core::kNoLoop, "control", {{1,1000}, {2,1}}},
            {defs::kLoopTypeId, 19, core::kNoLoop, "background", {{1,100}, {2,0}}},
            {112, 0, 0, "motor", {}},
            {defs::fixture_estop::kTypeId, 0, 0, "estop", {}},
            {defs::fixture_sensor::kTypeId, 0, 19, "sensor", {}}}};
        module_test::boot(c, store, estop ? std::span<const core::ModuleType *const>(kTypesWithEstop) : mod_mock::kTypes,
                          std::span(layout).first(estop ? 5U : 3U));
        if (command) {
            const core::Ref input{112,0,512};
            module_test::commandGroup(c, {&input,1});
        }
        REQUIRE(c.start().ok());
    }
    void ticks() { c.loop(0).runTick(1); c.loop(19).runTick(1); }
    bool send(int64_t at, float value, bool keepalive = false, uint8_t epoch = 1) {
        return module_test::sendCommand(c, std::span(&value, keepalive ? 0U : 1U), at, 0, epoch);
    }
    float value(uint16_t item) { return get(112, item); }
};
}

TEST_CASE("DISARM reports whether it cleared the armed bit (multi_controller/D-114)") {
    core::ArmState arm;
    CHECK_FALSE(arm.disarm(core::DisarmReason::Watchdog));
    REQUIRE(arm.commit(arm.ticket(), 1));
    CHECK(arm.disarm(core::DisarmReason::Watchdog));
    CHECK(arm.reason() == core::DisarmReason::Watchdog);
    CHECK_FALSE(arm.disarm(core::DisarmReason::Watchdog));
}

TEST_CASE("ARM tickets lose to every intervening disarm, even while disarmed") {
    core::ArmState arm;
    const auto ticket = arm.ticket(); arm.disarm();
    CHECK_FALSE(arm.commit(ticket,123));
    REQUIRE(arm.commit(arm.ticket(),456));
    uint32_t word; int64_t at;
    REQUIRE(arm.snapshot(word,at)); CHECK(at==456);
    for (unsigned i=0;i<100;++i) {
        core::ArmState racing; const auto before=racing.ticket();
        std::atomic<bool> go{false};
        std::thread fault([&] { while (!go.load()) { std::this_thread::yield(); } racing.disarm(core::DisarmReason::Fault,true); });
        go.store(true); (void)racing.commit(before,100); fault.join();
        CHECK(racing.status()==core::ArmStatus::Fault);
    }
}
namespace {
// A session-aware link as the USB lifecycle runs it (multi_controller/D-114): a loss closes
// the connection (a new token), and only then disarms.
struct LossModel {
    core::Core *core = nullptr;
    std::atomic<uint32_t> current{1};
    bool lose_after_check = false; // the loss lands between the guard check and the commit
    static bool open(const void *ctx, uint32_t connection) {
        auto *self = const_cast<LossModel *>(static_cast<const LossModel *>(ctx));
        const bool was_open = self->current.load() == connection;
        if (self->lose_after_check) { self->lose(); }
        return was_open;
    }
    void lose() { current.fetch_add(2); core->disarm(core::DisarmReason::Watchdog); lose_after_check = false; }
    core::ConnectionGuard guard(uint32_t connection) const { return {&LossModel::open, this, connection}; }
};
std::array<uint8_t, 4> systemRequest(defs::SystemOp op) {
    return {cw::kVersion, 7, static_cast<uint8_t>(defs::Family::System), static_cast<uint8_t>(op)};
}

void latchMockFault() {
    core_os::RealtimeScope rt(true);
    core_os::raiseDiag(codes::actuator_mock::kFaultInjected, 0);
    core_os::clearDiag(codes::actuator_mock::kFaultInjected, 0);
}
}
TEST_CASE("A disarm cancels queued ARM without cancelling later requests") {
    Safety s;
    core::CommandService service(s.c, {});
    struct QueuedCommand {
        std::array<uint8_t, 4> request;
        uint32_t disarm_generation;
    };
    std::array<uint8_t, 2 * sizeof(QueuedCommand)> storage{};
    rtos_util::Queue queue(storage, sizeof(QueuedCommand));
    const auto receive = [&](defs::SystemOp op) {
        const QueuedCommand command{systemRequest(op), s.c.disarmGeneration()};
        REQUIRE(queue.send(&command));
    };
    const auto execute = [&](core::Status expected, core::ArmStatus state) {
        QueuedCommand command{};
        REQUIRE(queue.receive(&command));
        std::array<uint8_t, cw::kResponseHeader> response{};
        REQUIRE(service.handle(command.request, response, {}, command.disarm_generation) == response.size());
        CHECK(response[4] == static_cast<uint8_t>(expected.result));
        CHECK(response[5] == static_cast<uint8_t>(expected.detail));
        REQUIRE(s.c.armStatus() == state);
    };
    const auto cancelled = core::Status::fail(core::Result::Busy, core::Detail::DisarmRaced);
    const auto accepted = core::Status::success();
    const auto disarm = systemRequest(defs::SystemOp::Disarm);
    std::array<uint8_t, cw::kResponseHeader> reply{};

    receive(defs::SystemOp::Arm);
    REQUIRE(core::fastDisarm(s.c, disarm, reply) == reply.size());
    REQUIRE(reply[4] == static_cast<uint8_t>(core::Result::Ok));
    receive(defs::SystemOp::Arm);
    execute(cancelled, core::ArmStatus::Disarmed);
    execute(accepted, core::ArmStatus::Armed);

    receive(defs::SystemOp::Arm);
    latchMockFault();
    execute(cancelled, core::ArmStatus::Fault);
    receive(defs::SystemOp::AckFault);
    receive(defs::SystemOp::Arm);
    execute(accepted, core::ArmStatus::Disarmed);
    s.c.monitor(core_os::nowUs());
    execute(accepted, core::ArmStatus::Armed);
}

namespace {
// A monitor run, on a thread of its own, that stays inside its stop gate until
// a command waits for the gate; `in_gate` runs just before it leaves. The
// native real-time guard counts the command's first sleep, which tells the
// monitor that it waits. A command that answers without waiting ends it too.
class HeldGate {
public:
    explicit HeldGate(core::Core &core, std::function<void()> in_gate = {}, int64_t now = core_os::nowUs()) {
        g_in_estop = [this, in_gate] {
            m_closed.store(true);
            while (!m_counting.load()) { std::this_thread::yield(); }
            while (!m_answered.load() && core_os::realtimeViolations() == m_violations) { std::this_thread::yield(); }
            m_met = core_os::realtimeViolations() != m_violations;
            if (in_gate) { in_gate(); }
        };
        m_monitor = std::thread([&core, now] { core.monitor(now); });
        while (!m_closed.load()) { std::this_thread::yield(); }
        m_violations = core_os::realtimeViolations(); // this set-up may be counted too
        m_counting.store(true);
    }
    ~HeldGate() { finish(); }
    HeldGate(const HeldGate &) = delete;
    HeldGate &operator=(const HeldGate &) = delete;
    /// Run `command`; its answer, with the monitor run over.
    template <typename Command> core::Status answer(Command command) {
        core::Status status;
        { core_os::RealtimeScope counted(true); status = command(); }
        finish();
        return status;
    }
    /// The command met the closed gate and waited. After answer().
    bool met() const { return m_met; }
private:
    void finish() {
        m_answered.store(true);
        if (m_monitor.joinable()) { m_monitor.join(); }
        g_in_estop = nullptr;
    }
    uint64_t m_violations = 0;
    core_os::native::RealtimeViolationSink m_sink = core_os::native::setRealtimeViolationSink(nullptr);
    struct RestoreSink {
        core_os::native::RealtimeViolationSink &sink;
        ~RestoreSink() { core_os::native::setRealtimeViolationSink(sink); }
    } m_restore{m_sink};
    std::atomic<bool> m_closed{false}, m_counting{false}, m_answered{false};
    bool m_met = false;
    std::thread m_monitor;
};
// A held gate opens as soon as the monitor's thread runs again, which a loaded
// machine can delay: here the bound is only a hang guard (about 10 s).
core::CoreConfig patient() {
    core::CoreConfig config;
    config.stop_gate_sleeps = 1000;
    return config;
}
const core::Status kRaced = core::Status::fail(core::Result::Busy, core::Detail::DisarmRaced);
bool same(core::Status a, core::Status b) { return a.result == b.result && a.detail == b.detail; }
}
TEST_CASE("ARM waits out the disarmed monitor's sweep (#434)") {
    Safety s(true, patient(), true);
    SUBCASE("the gate is closed when the ARM runs") {
        HeldGate gate(s.c);
        CHECK(gate.answer([&] { return s.c.arm(); }).ok());
        CHECK(gate.met());
    }
    SUBCASE("the gate closes between the ARM's checks and its commit") {
        struct Closing { core::Core &core; std::optional<HeldGate> gate; } closing{s.c, {}};
        const core::ConnectionGuard guard{[](const void *ctx, uint32_t) {
            auto &c = *const_cast<Closing *>(static_cast<const Closing *>(ctx));
            if (!c.gate) { c.gate.emplace(c.core); }
            return true;
        }, &closing, 1};
        core::Status status;
        { core_os::RealtimeScope counted(true); status = s.c.arm(guard); }
        REQUIRE(closing.gate);
        CHECK(closing.gate->answer([&] { return status; }).ok());
        CHECK(closing.gate->met());
    }
    SUBCASE("a whole sweep passes between the ARM's checks and its commit") {
        const core::ConnectionGuard guard{[](const void *ctx, uint32_t) {
            const_cast<core::Core *>(static_cast<const core::Core *>(ctx))->monitor(core_os::nowUs());
            return true;
        }, &s.c, 1};
        CHECK(s.c.arm(guard).ok());
    }
    CHECK(s.c.armStatus() == core::ArmStatus::Armed);
}
TEST_CASE("A real DISARM cancels an ARM at the closed stop gate, which is not repeated (#434)") {
    Safety s(true, patient(), true);
    const auto received = s.c.disarmGeneration();
    SUBCASE("a DISARM before the ARM runs is answered without waiting") {
        s.c.disarm();
        HeldGate gate(s.c);
        CHECK(same(gate.answer([&] { return s.c.arm({}, received); }), kRaced));
        CHECK_FALSE(gate.met());
    }
    SUBCASE("a DISARM while the ARM waits") {
        HeldGate gate(s.c, [&] { s.c.disarm(); });
        CHECK(same(gate.answer([&] { return s.c.arm({}, received); }), kRaced));
        CHECK(gate.met());
    }
    SUBCASE("a DISARM while an ARM without a receipt stamp waits") {
        HeldGate gate(s.c, [&] { s.c.disarm(); });
        CHECK(same(gate.answer([&] { return s.c.arm(); }), kRaced));
        CHECK(gate.met());
    }
    SUBCASE("a lost connection while the ARM waits") {
        LossModel link;
        link.core = &s.c;
        HeldGate gate(s.c, [&] { link.lose(); });
        const auto guard = link.guard(link.current.load());
        CHECK(same(gate.answer([&] { return s.c.arm(guard, received); }), kRaced));
        CHECK(gate.met());
    }
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    CHECK(s.c.arm({}, s.c.disarmGeneration()).ok()); // one received after it arms
}
TEST_CASE("A watchdog stop cancels an ARM received before it, not one received during it (#434)") {
    Safety s(true, patient(), true);
    REQUIRE(s.c.arm().ok());
    const auto before = s.c.disarmGeneration();
    s.ticks(); // the loops run: only the command watchdog expires
    HeldGate gate(s.c, {}, core_os::nowUs() + 200001); // disarms, then applies the force
    REQUIRE(s.c.disarmGeneration() != before);
    REQUIRE(s.c.lastDisarmReason() == core::DisarmReason::Watchdog);
    SUBCASE("before") {
        CHECK(same(gate.answer([&] { return s.c.arm({}, before); }), kRaced));
        CHECK_FALSE(gate.met());
        CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    }
    SUBCASE("during") {
        CHECK(gate.answer([&] { return s.c.arm({}, s.c.disarmGeneration()); }).ok());
        CHECK(gate.met());
        CHECK(s.c.armStatus() == core::ArmStatus::Armed);
    }
}
TEST_CASE("ACK_FAULT waits out the monitor's sweep but keeps a fault that latches meanwhile (#434)") {
    Safety s(true, patient(), true);
    latchMockFault();
    REQUIRE(s.c.armStatus() == core::ArmStatus::Fault);
    SUBCASE("only the sweep") {
        HeldGate gate(s.c);
        CHECK(gate.answer([&] { return s.c.acknowledgeFault(); }).ok());
        CHECK(gate.met());
        CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    }
    SUBCASE("a new fault while it waits, already recovered") {
        HeldGate gate(s.c, latchMockFault);
        CHECK(same(gate.answer([&] { return s.c.acknowledgeFault(); }), kRaced));
        CHECK(gate.met());
        CHECK(s.c.armStatus() == core::ArmStatus::Fault);
    }
}
TEST_CASE("ARM and ACK_FAULT give up on a stop gate that stays closed (#434)") {
    Safety s(true, {}, true);
    core::Status arm, acknowledge;
    // On the monitor's own thread, so the gate can't open before they answer.
    g_in_estop = [&] { arm = s.c.arm(); acknowledge = s.c.acknowledgeFault(); };
    s.c.monitor(core_os::nowUs());
    g_in_estop = nullptr;
    CHECK(same(arm, kRaced));
    CHECK(same(acknowledge, kRaced));
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    CHECK(s.c.arm().ok());
}
TEST_CASE("ARM on a stopped core is refused at once, not at its closed stop gate (#434)") {
    Safety s(true, patient(), true);
    const auto before = s.c.disarmGeneration();
    s.c.stop();
    CHECK(same(s.c.arm(), core::Status::fail(core::Result::Busy, core::Detail::NotAtBoot)));
    CHECK(same(s.c.arm({}, before), kRaced)); // the stop disarmed after this one was received
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
}

namespace {
// The byte side of a native Link for the production CoreLink: frames go in
// as the host sends them, and the core responses the link writes come back
// by sequence number.
class CoreLinkTransport final : public drivelink::link::ByteTransport {
public:
    void send(uint8_t type, std::span<const uint8_t> payload) {
        std::vector<uint8_t> frame(drivelink::protocol::frameSize(payload.size()));
        REQUIRE(drivelink::protocol::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size()) ==
                frame.size());
        std::lock_guard lock(m_mutex);
        m_input.insert(m_input.end(), frame.begin(), frame.end());
        m_received = true;
        m_changed.notify_all();
    }
    drivelink::link::ReceiveEvent waitForReceive(uint32_t timeout_ms) override {
        std::unique_lock lock(m_mutex);
        m_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return m_received; });
        m_received = false;
        return drivelink::link::ReceiveEvent::Wake;
    }
    size_t read(std::span<uint8_t> out) override {
        std::lock_guard lock(m_mutex);
        const auto n = std::min(out.size(), m_input.size());
        std::copy_n(m_input.begin(), n, out.begin());
        m_input.erase(m_input.begin(), m_input.begin() + static_cast<std::ptrdiff_t>(n));
        return n;
    }
    bool write(std::span<const uint8_t> bytes) override {
        std::lock_guard lock(m_mutex);
        while (!bytes.empty()) {
            size_t space = 0;
            auto *window = m_scanner.writable(space);
            const auto n = std::min(space, bytes.size());
            std::memcpy(window, bytes.data(), n);
            m_scanner.commit(n);
            bytes = bytes.subspan(n);
            drivelink::protocol::Scanner::Frame frame;
            while (m_scanner.next(frame)) {
                if (frame.msg_type == defs::msg::kCoreResponse && frame.len >= cw::kResponseHeader) {
                    m_responses.emplace_back(frame.payload, frame.payload + frame.len);
                }
            }
        }
        m_changed.notify_all();
        return true;
    }
    drivelink::link::Result drain(uint32_t) override { return drivelink::link::Result::Ok; }
    /// The response to request `seq`, waited for up to `wait` (a hang guard).
    std::optional<std::vector<uint8_t>> response(uint8_t seq, std::chrono::milliseconds wait = std::chrono::seconds(10)) {
        std::unique_lock lock(m_mutex);
        std::optional<std::vector<uint8_t>> found;
        m_changed.wait_for(lock, wait, [&] {
            for (const auto &r : m_responses) {
                if (r[1] == seq) { found = r; return true; }
            }
            return false;
        });
        return found;
    }
private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<uint8_t> m_input;
    bool m_received = false;
    drivelink::protocol::Scanner m_scanner{drivelink::protocol::kMaxPayload};
    std::vector<std::vector<uint8_t>> m_responses;
};
std::array<uint8_t, 4> systemRequest(defs::SystemOp op, uint8_t seq) {
    return {cw::kVersion, seq, static_cast<uint8_t>(defs::Family::System), static_cast<uint8_t>(op)};
}
bool responds(const std::optional<std::vector<uint8_t>> &response, core::Status expected) {
    return response && (*response)[4] == static_cast<uint8_t>(expected.result) &&
           (*response)[5] == static_cast<uint8_t>(expected.detail);
}
}
// The production CoreLink, not a copy of its queue handoff (#438): the RX
// callback stamps a queued command with the disarm generation, and the
// command task hands that stamp to the service.
TEST_CASE("CoreLink cancels an ARM that a DISARM overtook in its command queue") {
    Safety s;
    auto owned = std::make_unique<CoreLinkTransport>();
    auto &io = *owned;
    drivelink::link::Link link(std::move(owned), {core::platform::kMaxPayload, 4, 4, {"test_rx", 8192, 5},
                                                  {"test_tx", 8192, 5}});
    REQUIRE(link.isValid());
    core::CoreLink core_link(s.c, link); // its command task runs only by runManualTask
    REQUIRE(core_link.isValid());
    const auto send = [&](defs::SystemOp op, uint8_t seq) {
        const auto request = systemRequest(op, seq);
        io.send(defs::msg::kCoreCommand, request);
    };

    send(defs::SystemOp::Arm, 1);
    const auto generation = s.c.disarmGeneration();
    send(defs::SystemOp::Disarm, 2);
    // DISARM is answered on the RX path, after the ARM ahead of it was queued.
    REQUIRE(responds(io.response(2), core::Status::success()));
    CHECK(s.c.disarmGeneration() != generation);
    CHECK_FALSE(io.response(1, std::chrono::milliseconds(0)));

    REQUIRE(core_os::native::runManualTask("core_cfg"));
    CHECK(responds(io.response(1), core::Status::fail(core::Result::Busy, core::Detail::DisarmRaced)));
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);

    // A later ARM carries the current generation and arms. Its RX callback
    // runs on the link's worker, so run the task until it is answered.
    send(defs::SystemOp::Arm, 3);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    std::optional<std::vector<uint8_t>> armed;
    while (!armed && std::chrono::steady_clock::now() < deadline) {
        REQUIRE(core_os::native::runManualTask("core_cfg"));
        armed = io.response(3, std::chrono::milliseconds(1));
    }
    CHECK(responds(armed, core::Status::success()));
    CHECK(s.c.armStatus() == core::ArmStatus::Armed);
}

TEST_CASE("ARM commits only while its command's connection is open, whenever the loss lands (multi_controller/D-114)") {
    Safety s; LossModel link; link.core = &s.c;
    // Loss before the command is handled: the stale connection cannot ARM.
    const uint32_t first = link.current.load();
    link.lose();
    auto st = s.c.arm(link.guard(first));
    CHECK(st.detail == core::Detail::DisarmRaced); CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    // Rapid reconnect: the new connection arms, the old one still cannot.
    const uint32_t second = link.current.load();
    REQUIRE(s.c.arm(link.guard(second)).ok()); s.c.disarm();
    CHECK(s.c.arm(link.guard(first)).detail == core::Detail::DisarmRaced);
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    // Loss between the check and the commit: the disarm invalidates the ticket.
    link.lose_after_check = true;
    CHECK(s.c.arm(link.guard(second)).detail == core::Detail::DisarmRaced);
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    // Loss after the commit disarms with the watchdog reason, latching nothing.
    const uint32_t third = link.current.load();
    REQUIRE(s.c.arm(link.guard(third)).ok()); CHECK(s.c.armStatus() == core::ArmStatus::Armed);
    link.lose();
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    CHECK(s.c.lastDisarmReason() == core::DisarmReason::Watchdog);
    REQUIRE(s.c.arm(link.guard(link.current.load())).ok()); s.c.disarm();
    // A default guard is a permanent link: always open.
    REQUIRE(s.c.arm().ok()); s.c.disarm();
}
TEST_CASE("Commands from a closed connection execute nothing and get no reply (multi_controller/D-114)") {
    Safety s; LossModel link; link.core = &s.c;
    core::CommandService service(s.c, {});
    std::array<uint8_t, 64> response{};
    const uint32_t stale = link.current.load();
    link.lose();
    for (const auto op : {defs::SystemOp::Arm, defs::SystemOp::AckFault, defs::SystemOp::Save, defs::SystemOp::Reboot,
                          defs::SystemOp::FactoryReset}) {
        CAPTURE(static_cast<int>(op));
        const auto request = systemRequest(op);
        CHECK(service.handle(request, response, link.guard(stale)) == 0);
        CHECK(service.takeAfterReply() == core::AfterReply::None);
    }
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    // A fault stays latched: a stale ACK_FAULT cannot clear it.
    latchMockFault();
    CHECK(service.handle(systemRequest(defs::SystemOp::AckFault), response, link.guard(stale)) == 0);
    CHECK(s.c.armStatus() == core::ArmStatus::Fault);
    // The open connection's commands run and reply.
    const auto open = link.guard(link.current.load());
    REQUIRE(service.handle(systemRequest(defs::SystemOp::AckFault), response, open) >= 6);
    CHECK(response[4] == 0); CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
    REQUIRE(service.handle(systemRequest(defs::SystemOp::Arm), response, open) >= 6);
    CHECK(response[4] == 0); CHECK(s.c.armStatus() == core::ArmStatus::Armed);
    // ARM through the service also checks right before its commit.
    s.c.disarm(); link.lose_after_check = true;
    REQUIRE(service.handle(systemRequest(defs::SystemOp::Arm), response, link.guard(link.current.load())) >= 6);
    CHECK(response[5] == static_cast<uint8_t>(core::Detail::DisarmRaced));
    CHECK(s.c.armStatus() == core::ArmStatus::Disarmed);
}
TEST_CASE("ACK_FAULT, system SET and group CLEAR refuse loss after dispatch") {
    Safety s;
    LossModel link;
    link.core = &s.c;
    core::CommandService service(s.c, {});
    std::array<uint8_t, 64> response{};
    const auto after_dispatch_loss = [&](std::span<const uint8_t> request, core::Detail expected) {
        link.lose_after_check = true;
        REQUIRE(service.handle(request, response, link.guard(link.current.load())) >= 6);
        CHECK(response[5] == static_cast<uint8_t>(expected));
    };

    latchMockFault();
    after_dispatch_loss(systemRequest(defs::SystemOp::AckFault), core::Detail::DisarmRaced);
    CHECK(s.c.armStatus() == core::ArmStatus::Fault);
    link.lose_after_check = true;
    CHECK(s.c.acknowledgeFault(link.guard(link.current.load())).detail == core::Detail::DisarmRaced);
    CHECK(s.c.armStatus() == core::ArmStatus::Fault);
    REQUIRE(s.c.acknowledgeFault(link.guard(link.current.load())).ok());

    const core::Ref watchdog{defs::kSystemTypeId, 0, defs::system::kWatchdogMs};
    std::array<uint8_t, 13> set{};
    drivelink::protocol::wire::Writer writer(set.data(), set.size());
    writer.appendU8(cw::kVersion);
    writer.appendU8(7);
    writer.appendU8(static_cast<uint8_t>(defs::Family::Param));
    writer.appendU8(static_cast<uint8_t>(defs::ParamOp::Set));
    writer.appendU8(1);
    writer.appendU8(watchdog.type);
    writer.appendU8(watchdog.instance);
    writer.appendU16Le(watchdog.id);
    writer.appendU32Le(1000);
    uint32_t before = 0, after = 0;
    REQUIRE(s.c.params().get({&watchdog, 1}, {&before, 1}).ok());
    after_dispatch_loss(set, core::Detail::Withdrawn);
    REQUIRE(s.c.params().get({&watchdog, 1}, {&after, 1}).ok());
    CHECK(after == before);

    const auto *group = s.c.groups().info(core::GroupKind::Command, 1);
    REQUIRE(group);
    const uint8_t epoch = group->epoch;
    const std::array<uint8_t, 5> clear{cw::kVersion, 7, static_cast<uint8_t>(defs::Family::Group),
                                       static_cast<uint8_t>(defs::GroupOp::CmdClear), 1};
    after_dispatch_loss(clear, core::Detail::Withdrawn);
    CHECK(group->epoch == epoch);
}

TEST_CASE("A staged loop SET retains its connection until the loop accepts it") {
    Safety s;
    LossModel link;
    link.core = &s.c;
    const core::SetEntry entry{{defs::actuator_mock::kTypeId, 0, defs::actuator_mock::kGain}, defs::f32Bits(2.0F)};
    uint32_t before = 0, applied = 0;
    REQUIRE(s.c.params().get({&entry.ref, 1}, {&before, 1}).ok());
    core::PendingSet pending;
    REQUIRE(s.c.params().stage({&entry, 1}, {&applied, 1}, pending, link.guard(link.current.load())).ok());
    REQUIRE(pending.active());
    link.lose();
    s.ticks();
    CHECK(s.c.params().complete(pending, 0).detail == core::Detail::Withdrawn);
    REQUIRE(s.c.params().get({&entry.ref, 1}, {&applied, 1}).ok());
    CHECK(applied == before);
    REQUIRE(s.c.params().stage({&entry, 1}, {&applied, 1}, pending, link.guard(link.current.load())).ok());
    s.ticks();
    REQUIRE(s.c.params().complete(pending, 0).ok());
    REQUIRE(s.c.params().get({&entry.ref, 1}, {&applied, 1}).ok());
    CHECK(applied == entry.bits);
}

TEST_CASE("An expired monitor observation cannot stop a freshly re-armed epoch") {
    core::ArmState arm; REQUIRE(arm.commit(arm.ticket(),100));
    const auto evaluated = arm.ticket(); // monitor observed this epoch at its deadline
    arm.disarm(); REQUIRE(arm.commit(arm.ticket(),500));
    CHECK_FALSE(arm.claimStop(evaluated)); CHECK(arm.status()==core::ArmStatus::Armed);
    REQUIRE(arm.claimStop(arm.ticket())); // current observations can claim a stop
    CHECK_FALSE(arm.claimStop(arm.ticket())); // a second owner cannot clear its gate
    arm.disarm(core::DisarmReason::Watchdog);
    CHECK_FALSE(arm.commit(arm.ticket(),600)); // force application still owns the gate
    arm.word.fetch_and(~core::ArmState::kStopping);
    REQUIRE(arm.commit(arm.ticket(),700));
}
TEST_CASE("ARM requires a current command group and all interlocks") {
    Safety f(false);
    CHECK(f.c.arm().detail==core::Detail::NoCommandGroup);
    REQUIRE(f.c.groups().stageConfig(core::GroupKind::Command,0,0,1,{}).ok());
    f.ticks(); REQUIRE(f.c.groups().complete(core::GroupKind::Command,0,0).ok());
    REQUIRE(f.c.arm().ok()); CHECK(f.c.params().armed());
    f.c.disarm();
    core_os::raiseDiag(codes::actuator_mock::kArmBlocked,0);
    CHECK(f.c.arm().detail==core::Detail::BlocksArm);
    core_os::clearDiag(codes::actuator_mock::kArmBlocked,0);
    REQUIRE(f.c.arm().ok()); f.c.disarm();
    uint8_t instance = 255; REQUIRE(f.c.addInstance(115,19,"new",instance).ok());
    CHECK(f.c.arm().detail==core::Detail::RebootPending);
}
TEST_CASE("Arming resets inputs and never replays pre-arm values through keepalives") {
    Safety f;
    REQUIRE(f.send(core_os::nowUs(),.8F)); REQUIRE(f.c.arm().ok());
    REQUIRE(f.send(core_os::nowUs()+1,0,true)); f.ticks(); CHECK(f.value(512)==0);
    REQUIRE(f.send(core_os::nowUs()+1,.8F)); f.ticks(); CHECK(f.value(512)==.8F);
    // Disarm and re-arm entirely between two loop ticks.
    REQUIRE(f.send(core_os::nowUs(),.5F)); f.c.disarm(); REQUIRE(f.c.arm().ok());
    REQUIRE(f.send(core_os::nowUs()+1,0,true)); f.ticks(); CHECK(f.value(512)==0);
    REQUIRE(f.send(core_os::nowUs()+1,.4F)); f.ticks(); CHECK(f.value(512)==.4F);
    f.c.disarm(); f.ticks(); CHECK(f.value(512)==0);
}
TEST_CASE("Disarming faults latch synchronously and ACK requires recovery") {
    Safety f; REQUIRE(f.c.arm().ok());
    { core_os::RealtimeScope rt(true); core_os::raiseDiag(codes::actuator_mock::kFaultInjected,0); }
    CHECK(f.c.armStatus()==core::ArmStatus::Fault); CHECK_FALSE(f.c.params().armed());
    CHECK(f.c.arm().detail==core::Detail::FaultLatched);
    CHECK(f.c.acknowledgeFault().detail==core::Detail::FaultActive);
    f.c.disarm(); CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    { core_os::RealtimeScope rt(true); core_os::clearDiag(codes::actuator_mock::kFaultInjected,0); }
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    REQUIRE(f.c.acknowledgeFault().ok()); REQUIRE(f.c.arm().ok());
    const core::SetEntry watchdog{{0,0,defs::system::kWatchdogMs},50}; uint32_t applied;
    CHECK(f.c.params().set({&watchdog,1},{&applied,1}).result==core::Result::Armed);
}
TEST_CASE("Record and counter occurrences also drive the synchronous disarm interlock") {
    Safety f;
    auto code = codes::core::kCommandDropped; code.disarms = true;
    REQUIRE(f.c.arm().ok());
    core_os::countDiag(code,0); CHECK(f.c.params().armed());
    { core_os::RealtimeScope rt(true); core_os::countDiag(code,1); }
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    REQUIRE(f.c.acknowledgeFault().ok()); REQUIRE(f.c.arm().ok());
    code = codes::core::kInstanceStartFailed; code.disarms = true;
    core_os::reportDiag(code,0,0,0);
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
}
TEST_CASE("Active startup diagnostics seed the fault latch before loop gates open") {
    module_test::Manual manual; core_os::KvStore store; core::Core c(core::CoreConfig{});
    REQUIRE(c.init(mod_mock::kTypes).ok()); REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
    core_os::raiseDiag(codes::actuator_mock::kFaultInjected,0);
    REQUIRE(c.start().ok());
    core_os::clearDiag(codes::actuator_mock::kFaultInjected,0);
    CHECK(c.armStatus()==core::ArmStatus::Fault); REQUIRE(c.acknowledgeFault().ok());
}
TEST_CASE("The monitor stops an actuator when its loop cannot process a disarm") {
    Safety f; REQUIRE(f.c.arm().ok()); REQUIRE(f.send(core_os::nowUs()+1,1)); f.ticks(); f.ticks();
    const float velocity = f.value(256); REQUIRE(velocity>0);
    const auto base=core_os::nowUs(); f.c.monitor(base);
    { core_os::RealtimeScope rt(true); f.c.monitor(base+9000); }
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    CHECK(f.c.lastDisarmReason()==core::DisarmReason::LoopStalled);
    // Bypass Loop::runTick: no arm transition and the old duty is still 1.
    // The monitor's independent force must make the actuator decay instead.
    REQUIRE(f.value(512)==1);
    f.c.findRecord(112,0)->object->tick({base+10000,.01F,1});
    CHECK(f.value(256)<velocity);
    CHECK(f.c.acknowledgeFault().detail==core::Detail::FaultActive);
    f.ticks(); f.c.monitor(base+10000);
    REQUIRE(f.c.acknowledgeFault().ok()); CHECK(f.value(512)==0);
}
TEST_CASE("The monitor covers sparse non-real-time loops and recovers while disarmed") {
    Safety f; REQUIRE(f.c.arm().ok()); f.ticks();
    const auto base=core_os::nowUs(); f.c.monitor(base);
    f.c.loop(0).runTick(1); f.c.monitor(base+40000);
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    auto &table=core_os::native::diagTable();
    CHECK((table.read(table.resolve(codes::core::kLoopStalled.slot,19)).state & diag::protocol::kStateActive) != 0);
    f.ticks(); f.c.monitor(base+41000); REQUIRE(f.c.acknowledgeFault().ok());
}
TEST_CASE("Watchdog uses only valid post-arm receipts, with an initial grace period") {
    Safety f; REQUIRE(f.send(core_os::nowUs(),.5F)); REQUIRE(f.c.arm().ok());
    const auto base=core_os::nowUs(); f.ticks(); f.c.monitor(base);
    SUBCASE("pre-arm and rejected frames do not feed") {
        REQUIRE_FALSE(f.send(base+199000,.5F,false,99));
        f.ticks(); f.c.monitor(base+200001);
        CHECK(f.c.armStatus()==core::ArmStatus::Disarmed);
        CHECK(f.c.lastDisarmReason()==core::DisarmReason::Watchdog);
        CHECK_FALSE(f.c.blocksArm()); REQUIRE(f.c.arm().ok());
    }
    SUBCASE("a prefix-only keepalive feeds without applying values") {
        REQUIRE(f.send(base+199000,0,true)); f.ticks(); f.c.monitor(base+200001);
        CHECK(f.c.armStatus()==core::ArmStatus::Armed); CHECK(f.value(512)==0);
    }
}
TEST_CASE("A type flagged emergency_stop is stopped on the watchdog, stall and Shutdown paths") {
    g_estop_stops = 0; g_sensor_stops = 0;
    Safety f(true, {}, true);
    REQUIRE(f.c.findRecord(drivelink::protocol::defs::fixture_estop::kTypeId,0)->state==core::InstanceState::Running);
    REQUIRE(f.c.findRecord(drivelink::protocol::defs::fixture_sensor::kTypeId,0)->state==core::InstanceState::Running);
    REQUIRE(f.send(core_os::nowUs(),.5F)); REQUIRE(f.c.arm().ok());
    const auto base=core_os::nowUs(); f.ticks(); f.c.monitor(base);
    const int armed = g_estop_stops.load();
    SUBCASE("watchdog") {
        f.ticks(); f.c.monitor(base+200001);
        CHECK(f.c.lastDisarmReason()==core::DisarmReason::Watchdog);
        CHECK(g_estop_stops.load() > armed);
    }
    SUBCASE("loop stall") {
        { core_os::RealtimeScope rt(true); f.c.monitor(base+9000); }
        CHECK(f.c.lastDisarmReason()==core::DisarmReason::LoopStalled);
        CHECK(g_estop_stops.load() > armed);
    }
    SUBCASE("Shutdown") {
        f.c.stop();
        CHECK(f.c.lastDisarmReason()==core::DisarmReason::Shutdown);
        CHECK(g_estop_stops.load() == armed + 2); // before and after the loops stop
    }
    CHECK(g_sensor_stops.load() == 0); // not flagged, not an actuator
}
TEST_CASE("Fast DISARM validates exact bodies, bypasses service state, and preserves Fault") {
    Safety f; core::CommandService service(f.c,{}); REQUIRE(f.c.arm().ok());
    std::array<uint8_t,6> out{}; std::array<uint8_t,5> request{cw::kVersion,77,1,3,0};
    REQUIRE(core::fastDisarm(f.c,request,out)==6); CHECK(out[4]!=0); CHECK(f.c.params().armed());
    REQUIRE(core::fastDisarm(f.c,{request.data(),4},out)==6); CHECK(out[1]==77); CHECK(out[4]==0); CHECK_FALSE(f.c.params().armed());
    core_os::raiseDiag(codes::actuator_mock::kFaultInjected,0);
    REQUIRE(core::fastDisarm(f.c,{request.data(),4},out)==6); CHECK(f.c.armStatus()==core::ArmStatus::Fault);
}
TEST_CASE("The limits in effect override the saved ones in GET; GET_PENDING keeps those") {
    core::CoreConfig config; config.max_loops=3; config.max_instances=23;
    config.subscription_groups=3; config.command_groups=2; config.group_entries=12;
    config.configure_system=nullptr; // fixed by this test
    Safety f(true,config);
    const std::array<core::Ref,5> refs{{{0,0,16},{0,0,17},{0,0,18},{0,0,19},{0,0,20}}};
    std::array<uint32_t,5> values{}; REQUIRE(f.c.params().get(refs,values).ok());
    CHECK(values==std::array<uint32_t,5>{3,23,3,2,12});
    REQUIRE(f.c.getPending(refs,values).ok());
    CHECK(values==std::array<uint32_t,5>{4,16,8,8,64});
    REQUIRE(f.c.save().ok());
    f.c.stop(); config.group_entries=7;
    core::Core rebooted(config); REQUIRE(rebooted.init(mod_mock::kTypes).ok()); REQUIRE(rebooted.boot(core::prepareBoot(f.store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
    REQUIRE(rebooted.params().get(refs,values).ok()); CHECK(values[4]==7);
}
TEST_CASE("Sparse diagnostic exhaustion preserves safety identities through recovery") {
    Safety f; REQUIRE(f.c.arm().ok()); auto &table=core_os::native::diagTable();
    for (unsigned i=0;i<255;++i) { (void)table.resolve(codes::core::kCommandDropped.slot,static_cast<uint8_t>(i)); }
    core_os::raiseDiag(codes::actuator_mock::kFaultInjected,254);
    core_os::raiseDiag(codes::actuator_mock::kFaultInjected,253);
    CHECK(f.c.armStatus()==core::ArmStatus::Fault);
    core_os::clearDiag(codes::actuator_mock::kFaultInjected,254);
    CHECK(f.c.acknowledgeFault().detail==core::Detail::FaultActive);
    core_os::clearDiag(codes::actuator_mock::kFaultInjected,253);
    REQUIRE(f.c.acknowledgeFault().ok()); REQUIRE(f.c.arm().ok());
}
