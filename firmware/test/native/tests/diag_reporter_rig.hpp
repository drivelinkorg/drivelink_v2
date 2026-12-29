#pragma once

// The device's diagnostics (diag.cpp, its Reporter and its sink) on a native Link, seen from the host.
// Its clock stands still until the test moves it, so every wait of the reporter that reads the clock
// ends when the test says so. Between two passes it still sleeps for diag.poll_ms, 10 ms here.

#include <initializer_list>
#include <memory>
#include <string_view>
#include <thread>

#include "core_link_rig.hpp"
#include "diag.hpp"
#include "diag_platform_config.hpp"
#include "diag_reporter.hpp"
#include "diag_restart.hpp"
#include "diag_internal.hpp"
#include "doctest.h"
#include "drivelink/link.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/wire_codec.hpp"

namespace diag_reporter_test {

using core_link_test::Payload;
namespace msg = drivelink::protocol::defs::msg;
namespace codes = diag::codes;
using namespace std::chrono_literals;

/// Holds the reporter's task at its next look at the clock.
class Gate {
public:
    /// For a reporter that hasn't started yet.
    void arm()
    {
        std::lock_guard lock(m_mutex);
        m_closed = true;
    }
    /// Returns once the reporter stands there.
    void close()
    {
        std::unique_lock lock(m_mutex);
        m_closed = true;
        REQUIRE(m_changed.wait_for(lock, 10s, [this] { return m_waiting; }));
    }
    /// Returns once the reporter has gone on.
    void open()
    {
        std::unique_lock lock(m_mutex);
        m_closed = false;
        m_changed.notify_all();
        m_changed.wait(lock, [this] { return !m_waiting; });
    }
    /// From the reporter's task.
    void pass()
    {
        std::unique_lock lock(m_mutex);
        ++m_looks;
        if (!m_closed) { return; }
        m_waiting = true;
        m_changed.notify_all();
        m_changed.wait(lock, [this] { return !m_closed; });
        m_waiting = false;
        m_changed.notify_all();
    }

    /// How often the reporter has looked at the clock.
    unsigned looks()
    {
        std::lock_guard lock(m_mutex);
        return m_looks;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    unsigned m_looks = 0;
    bool m_closed = false;
    bool m_waiting = false;
};

inline Gate g_gate;
inline std::atomic<uint64_t> g_now_us{0};
inline constexpr uint8_t kResetReason = 4;
inline constexpr std::string_view kVersion = "1.2.3-test";
/// The raw error that the platform calls a timeout.
inline constexpr int32_t kTimeoutError = 263;

/// The instance slots that all codes share.
inline constexpr size_t kInstanceSlots = diag::detail::kRuntimeSlots - diag::kSlotCount;
/// The link's transmit buffers. A full record queue fits, so only block() makes the reporter wait for one.
inline constexpr size_t kPoolDepth = 20;

/// What a counter, an entry and an event about one code begin with.
struct Identity {
    uint8_t source = 0, instance = 0;
    uint16_t code = 0;

    bool is(const diag::Code &wanted, uint8_t wanted_instance = 255) const
    {
        return source == static_cast<uint8_t>(wanted.source) && code == wanted.code && instance == wanted_instance;
    }
    void read(drivelink::protocol::wire::Reader &in)
    {
        source = in.readU8();
        instance = in.readU8();
        code = in.readU16Le();
    }
};
struct Counter : Identity {
    uint32_t delta = 0, total = 0;
};
struct Event : Identity {
    enum Kind : uint8_t { Record = 1, CounterDelta = 2, Cleared = 3, Boot = 4 };
    uint8_t kind = 0;
    uint64_t timestamp_us = 0;
    uint8_t severity = 0;
    uint8_t category = 0;
    int32_t raw_error = 0;
    uint32_t arg0 = 0, arg1 = 0;
    std::vector<Counter> counters;
    uint8_t reset_reason = 0, instances_ok = 0, instances_failed = 0, safe_mode = 0;

    bool is(uint8_t wanted_kind, const diag::Code &wanted, uint8_t wanted_instance = 255) const
    {
        return kind == wanted_kind && Identity::is(wanted, wanted_instance);
    }
};
struct Entry : Identity {
    uint8_t state = 0;
    uint32_t count = 0;
};
inline constexpr uint8_t kOccurred = 1, kActive = 2; // of Entry::state
inline constexpr uint8_t kGetInfo = 1, kGetEntries = 2, kClear = 3;
inline constexpr uint8_t kOk = 0, kInvalidArgument = 1, kNotSupported = 2;
inline constexpr uint8_t kNoAnswer = 0xEE; // not on the wire

/// Decoded field by field here, from docs/protocol/diag.md, not with the firmware's own structs.
inline Event decodeEvent(const Payload &payload, uint16_t &seq)
{
    drivelink::protocol::wire::Reader in(payload.data(), payload.size());
    Event e;
    CHECK(in.readU8() == 4); // the wire version
    seq = in.readU16Le();
    e.kind = in.readU8();
    CHECK(in.readU8() == 0); // flags, reserved
    e.timestamp_us = in.readU64Le();
    switch (e.kind) {
        case Event::Record:
            e.severity = in.readU8();
            e.read(in);
            e.category = in.readU8();
            e.raw_error = in.readI32Le();
            e.arg0 = in.readU32Le();
            e.arg1 = in.readU32Le();
            break;
        case Event::CounterDelta:
            e.counters.resize(in.readU8());
            for (auto &c : e.counters) {
                c.read(in);
                c.delta = in.readU32Le();
                c.total = in.readU32Le();
            }
            break;
        case Event::Cleared:
            e.read(in);
            break;
        case Event::Boot:
            e.reset_reason = in.readU8();
            e.instances_ok = in.readU8();
            e.instances_failed = in.readU8();
            e.safe_mode = in.readU8();
            break;
        default: FAIL("unknown event kind ", static_cast<int>(e.kind));
    }
    CHECK(in.done());
    return e;
}

struct Response {
    uint8_t op = 0, result = kNoAnswer;
    Payload body;
};

/// One boot of the device. The reporter starts with start(), so a case can report before it.
struct Rig {
    std::unique_ptr<core_link_test::Transport> owned = std::make_unique<core_link_test::Transport>();
    core_link_test::Transport &host = *owned;
    drivelink::link::Link link{std::move(owned), linkConfig()};
    std::unique_ptr<diag::Reporter> reporter;

    Rig()
    {
        diag::native::restart();
        diag::setPollMs(10);
        g_now_us.store(1'000'000);
        REQUIRE(link.isValid());
        REQUIRE(link.registerCallback(msg::kCoreCommand, [this](const drivelink::link::RxFrame &) {
            std::lock_guard lock(m_mutex);
            ++m_markers;
            m_changed.notify_all();
        }, m_marker) == drivelink::link::Result::Ok);
    }
    ~Rig()
    {
        g_gate.open();
        diag::setDisarmHandler(nullptr, nullptr);
        reporter.reset();
        m_marker.reset();
    }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    void start(const diag::ReporterConfig &config = {})
    {
        reporter = std::make_unique<diag::Reporter>(link, config);
        REQUIRE(reporter->isValid());
    }
    /// start(), with the Boot event out of the way.
    void startAndBoot()
    {
        start();
        CHECK(event().kind == Event::Boot);
    }

    // -- Time ----------------------------------------------------------------

    static void advanceMs(uint32_t ms) { g_now_us.fetch_add(uint64_t{ms} * 1000U); }

    /// Returns after a whole pass of the reporter that began after the call. Needs a free link.
    void settle()
    {
        // A pass answers at most kQueryQueueDepth queries. So the first ones can fall into a pass that was
        // under way, the next ones into a whole one, and the last one shows that it has ended.
        for (size_t i = 0; i < 2 * diag::platform::kQueryQueueDepth + 1; ++i) { (void)query(kGetInfo); }
    }
    /// Let the reporter finish what is due and stop it at the start of a pass, until g_gate.open().
    void hold()
    {
        settle();
        g_gate.close();
    }

    // -- Events --------------------------------------------------------------

    // What doesn't come fails a CHECK and reads as an empty event or answer. A REQUIRE would throw out of the
    // CHECK that a case calls these from, which then says nothing about the behavior.

    /// The next event. Every event of a case passes here, so none may be missing or come twice.
    Event event()
    {
        const auto payload = host.next(msg::kDiagEvent, m_patience);
        CHECK_MESSAGE(payload, "an event is missing");
        if (!payload) {
            m_patience = 0ms; // the others that are missing needn't be waited for
            return {};
        }
        uint16_t seq = 0;
        auto e = decodeEvent(*payload, seq);
        CHECK(seq == m_next_seq);
        m_next_seq = static_cast<uint16_t>(seq + 1U);
        return e;
    }
    /// Whether the reporter has nothing more to send now.
    bool quiet()
    {
        settle();
        return noneArrived();
    }
    /// Whether every event that got here was taken.
    bool noneArrived() { return !host.next(msg::kDiagEvent, 0ms); }

    // -- Queries -------------------------------------------------------------

    /// Send a query as it is. Returns once the reporter has it in its queue, or has refused it.
    void send(const Payload &payload)
    {
        host.send(msg::kDiagQuery, payload);
        std::unique_lock lock(m_mutex);
        const unsigned before = m_markers;
        lock.unlock();
        host.send(msg::kCoreCommand, {}); // the link takes frames in one after the other
        lock.lock();
        REQUIRE(m_changed.wait_for(lock, 10s, [&] { return m_markers != before; }));
    }
    uint8_t ask(uint8_t op, std::initializer_list<uint8_t> body = {})
    {
        const uint8_t seq = ++m_query_seq;
        Payload payload{4, seq, op};
        payload.insert(payload.end(), body.begin(), body.end());
        send(payload);
        return seq;
    }
    Response response(uint8_t seq)
    {
        const auto payload = host.next(msg::kDiagQueryResponse);
        const bool whole = payload && payload->size() >= 4;
        CHECK_MESSAGE(whole, "the answer to a query is missing or cut short");
        if (!whole) { return {}; }
        CHECK((*payload)[0] == 4);
        CHECK((*payload)[1] == seq);
        return {(*payload)[2], (*payload)[3], Payload(payload->begin() + 4, payload->end())};
    }
    Response query(uint8_t op, std::initializer_list<uint8_t> body = {})
    {
        auto answer = response(ask(op, body));
        CHECK(answer.op == op);
        return answer;
    }
    /// All that GetEntries lists. `pages`: how many answers it took.
    std::vector<Entry> entries(size_t *pages = nullptr)
    {
        std::vector<Entry> all;
        size_t asked = 0;
        for (uint8_t start = 0; start != 0xFF;) {
            ++asked;
            const auto answer = query(kGetEntries, {start});
            CHECK(answer.result == kOk);
            if (answer.result != kOk) { break; }
            drivelink::protocol::wire::Reader in(answer.body.data(), answer.body.size());
            const uint8_t total = in.readU8();
            const uint8_t next = in.readU8();
            const uint8_t count = in.readU8();
            for (unsigned i = 0; i < count; ++i) {
                Entry e;
                e.read(in);
                e.state = in.readU8();
                e.count = in.readU32Le();
                all.push_back(e);
            }
            CHECK(in.done());
            if (next == 0xFF) { CHECK(all.size() == total); }
            CHECK(next > start);
            if (next <= start) { break; } // or this never ends
            start = next;
        }
        if (pages != nullptr) { *pages = asked; }
        return all;
    }
    std::optional<Entry> entry(const diag::Code &code, uint8_t instance = 255)
    {
        const auto all = entries();
        const auto at = std::ranges::find_if(all, [&](const Entry &e) { return e.is(code, instance); });
        return at == all.end() ? std::nullopt : std::optional(*at);
    }
    uint32_t count(const diag::Code &code, uint8_t instance = 255)
    {
        const auto e = entry(code, instance);
        return e ? e->count : 0;
    }

    // -- The link's buffers --------------------------------------------------

    /// Take `n` of the link's transmit buffers. Nothing gets out until unblock().
    void block(size_t n = kPoolDepth)
    {
        host.block(true);
        for (size_t i = 0; i < n; ++i) {
            REQUIRE(link.sendCommand(msg::kCoreResponse, nullptr, 0) == drivelink::link::Result::Ok);
        }
        m_taken = n;
    }
    /// Let everything out. The buffers that block() took are free again when this returns.
    void unblock()
    {
        host.block(false);
        for (; m_taken != 0; --m_taken) { REQUIRE(host.next(msg::kCoreResponse)); }
        REQUIRE(link.waitTxIdle(10000) == drivelink::link::Result::Ok);
    }
    /// Open the gate until the reporter has tried `n` times to send something, let it end that pass and
    /// close the gate again. The clock stands still, so after a failure it tries nothing more meanwhile.
    void letTry(unsigned n)
    {
        // Behind its last try a pass looks at the clock at most twice: for the wait after a failure and for
        // the time of a counter event. The next look is a new pass, which has nothing to do.
        constexpr unsigned kRestOfPass = 3;
        const unsigned attempts = host.attempts();
        g_gate.open();
        waitFor([&] { return host.attempts() - attempts >= n; });
        const unsigned looks = g_gate.looks();
        waitFor([&] { return g_gate.looks() - looks >= kRestOfPass; });
        g_gate.close();
        CHECK(host.attempts() - attempts == n);
    }

private:
    static drivelink::link::Config linkConfig()
    {
        auto config = core_link_test::linkConfig(60000); // so long that a blocked frame stays in its buffer
        config.command_depth = kPoolDepth;
        return config;
    }
    template <class Condition>
    static void waitFor(Condition holds)
    {
        const auto until = std::chrono::steady_clock::now() + 10s; // a hang guard
        while (!holds() && std::chrono::steady_clock::now() < until) { std::this_thread::sleep_for(1ms); }
        REQUIRE(holds());
    }

    std::mutex m_mutex;
    std::condition_variable m_changed;
    unsigned m_markers = 0;
    drivelink::link::CallbackRegistration m_marker;
    uint16_t m_next_seq = 0;
    std::chrono::milliseconds m_patience = 10s; // a hang guard
    uint8_t m_query_seq = 0;
    size_t m_taken = 0;
};

/// Codes of each kind. `kClearingRecord` clears, which no record in the registry does today.
inline constexpr auto &kRecord = codes::core::kNvsWriteFailed;
inline constexpr auto &kWarning = codes::core::kUsbLinkLost;
inline constexpr auto &kCounter = codes::core::kCommandDropped;
inline constexpr auto &kDisarming = codes::core::kLoopStalled;
inline constexpr auto &kBlocking = codes::actuator_mock::kArmBlocked;
inline constexpr diag::Code kClearingRecord = [] {
    auto code = kRecord;
    code.clears = true;
    return code;
}();

} // namespace diag_reporter_test
