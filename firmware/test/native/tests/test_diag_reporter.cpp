// The device's diagnostics as a host sees them: diag.cpp, its Reporter and its sink over a native Link.
// The contract is docs/protocol/diag.md.

#include "diag_reporter_rig.hpp"

#include <array>
#include <set>
#include <string>
#include <tuple>

#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/framing.hpp"

using namespace diag_reporter_test;

namespace {

/// What a disarm handler has seen.
struct Disarms {
    std::vector<diag::Code> codes;
    static void note(void *self, diag::Code code) { static_cast<Disarms *>(self)->codes.push_back(code); }
};

/// `e` carries one counter, that of `code`, with this change and total.
void checkCounter(const Event &e, const diag::Code &code, uint32_t delta, uint32_t total)
{
    REQUIRE(e.kind == Event::CounterDelta);
    REQUIRE(e.counters.size() == 1);
    CHECK(e.counters[0].is(code));
    CHECK(e.counters[0].delta == delta);
    CHECK(e.counters[0].total == total);
}

/// Use up the slots that instances share.
void fillInstanceSlots()
{
    for (size_t i = 0; i < kInstanceSlots; ++i) { diag::count(kCounter, 1, static_cast<uint8_t>(i)); }
}

} // namespace

// -- Boot ----------------------------------------------------------------------

TEST_CASE("Diagnostics Boot: it comes first and once, then the records from before with the time of their report")
{
    Rig rig;
    g_now_us = 1'000;
    diag::report(kRecord, 1, 0, 0);
    g_now_us = 2'000;
    diag::report(kWarning, 0, 0, 0);
    g_now_us = 5'000;
    diag::ReporterConfig config;
    config.setBoot(6, 2, true);
    rig.start(config);

    const auto boot = rig.event();
    CHECK(boot.kind == Event::Boot);
    CHECK(boot.timestamp_us == 5'000);
    CHECK(boot.reset_reason == kResetReason);
    CHECK(boot.instances_ok == 6);
    CHECK(boot.instances_failed == 2);
    CHECK(boot.safe_mode == 1);
    const auto first = rig.event();
    CHECK(first.is(Event::Record, kRecord));
    CHECK(first.timestamp_us == 1'000);
    const auto second = rig.event();
    CHECK(second.is(Event::Record, kWarning));
    CHECK(second.timestamp_us == 2'000);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics Boot: without a host it waits for the first one, and records wait behind it")
{
    Rig rig;
    rig.host.lose();
    diag::report(kRecord, 1, 0, 0);
    g_gate.arm();
    rig.start();
    rig.letTry(1);
    CHECK(rig.noneArrived());
    rig.host.reconnect();
    Rig::advanceMs(100);
    g_gate.open();
    CHECK(rig.event().kind == Event::Boot);
    CHECK(rig.event().is(Event::Record, kRecord));
    CHECK(rig.quiet());
}

// -- Records -------------------------------------------------------------------

TEST_CASE("Diagnostics records: every field reaches the host")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    const auto reported = g_now_us.load();
    diag::report(kRecord, kTimeoutError, 0x01020304, 0xF0E0D0C0, 7);
    Rig::advanceMs(1);
    g_gate.open();
    auto e = rig.event();
    CHECK(e.is(Event::Record, kRecord, 7));
    CHECK(e.timestamp_us == reported);
    CHECK(e.severity == static_cast<uint8_t>(diag::Severity::Error));
    CHECK(e.raw_error == kTimeoutError);
    CHECK(e.category == static_cast<uint8_t>(drivelink::protocol::defs::ErrorCategory::Timeout));
    CHECK(e.arg0 == 0x01020304);
    CHECK(e.arg1 == 0xF0E0D0C0);

    // Through core_os, as the core and the modules report.
    core_os::reportDiag(kWarning, -5, 1, 2);
    e = rig.event();
    CHECK(e.is(Event::Record, kWarning));
    CHECK(e.severity == static_cast<uint8_t>(diag::Severity::Warning));
    CHECK(e.raw_error == -5);
    CHECK(e.category == static_cast<uint8_t>(drivelink::protocol::defs::ErrorCategory::Fail));
    CHECK(e.arg0 == 1);
    CHECK(e.arg1 == 2);
    core_os::reportDiag(kWarning, -5, 1, 2, 9);
    CHECK(rig.event().is(Event::Record, kWarning, 9));
    core_os::countDiag(kCounter, 3, 9);
    CHECK(rig.count(kCounter, 9) == 3);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics records: one that clears sends Cleared once")
{
    Rig rig;
    rig.startAndBoot();
    diag::clear(kClearingRecord); // not active: nothing to clear
    diag::report(kClearingRecord, 1, 0, 0);
    CHECK(rig.event().is(Event::Record, kRecord));
    CHECK(rig.entry(kRecord)->state == (kOccurred | kActive));
    rig.hold();
    diag::clear(kClearingRecord);
    const auto cleared = g_now_us.load();
    Rig::advanceMs(1);
    g_gate.open();
    const auto e = rig.event();
    CHECK(e.is(Event::Cleared, kRecord));
    CHECK(e.timestamp_us == cleared);
    diag::clear(kClearingRecord);
    CHECK(rig.quiet());
    CHECK(rig.entry(kRecord)->state == kOccurred);
}

// -- Latched conditions ----------------------------------------------------------

TEST_CASE("Diagnostics latched: a raise and a clear before the reporter wakes both go out, the present state last")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    diag::raise(kDisarming, 1);
    diag::clear(kDisarming, 1);
    Rig::advanceMs(1);
    const auto seen = g_now_us.load();
    g_gate.open();
    auto e = rig.event();
    CHECK(e.is(Event::Record, kDisarming, 1));
    CHECK(e.severity == static_cast<uint8_t>(diag::Severity::Error));
    CHECK(e.timestamp_us == seen); // when the reporter saw it
    CHECK(rig.event().is(Event::Cleared, kDisarming, 1));

    diag::raise(kDisarming, 1);
    CHECK(rig.event().is(Event::Record, kDisarming, 1));
    CHECK(rig.quiet());
    rig.hold();
    diag::clear(kDisarming, 1);
    diag::raise(kDisarming, 1);
    g_gate.open();
    CHECK(rig.event().is(Event::Cleared, kDisarming, 1));
    CHECK(rig.event().is(Event::Record, kDisarming, 1));
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics latched: repeats send one record but count")
{
    Rig rig;
    rig.startAndBoot();
    for (int i = 0; i < 3; ++i) { diag::raise(kBlocking); }
    CHECK(rig.event().is(Event::Record, kBlocking));
    CHECK(rig.quiet());
    diag::raise(kBlocking); // while it is active
    CHECK(rig.quiet());
    CHECK(rig.count(kBlocking) == 4);
}

TEST_CASE("Diagnostics latched: one that ends sends Cleared once")
{
    Rig rig;
    rig.startAndBoot();
    diag::clear(kDisarming, 1); // never raised
    CHECK(rig.quiet());
    diag::raise(kDisarming, 1);
    CHECK(rig.event().is(Event::Record, kDisarming, 1));
    diag::clear(kDisarming, 1);
    CHECK(rig.event().is(Event::Cleared, kDisarming, 1));
    diag::clear(kDisarming, 1); // as a module does with every good reading
    CHECK(rig.quiet());
    CHECK(rig.entry(kDisarming, 1)->state == kOccurred);
}

TEST_CASE("Diagnostics latched: each instance has a state of its own")
{
    Rig rig;
    rig.startAndBoot();
    diag::raise(kDisarming, 1);
    CHECK(rig.event().is(Event::Record, kDisarming, 1));
    diag::raise(kDisarming, 2);
    CHECK(rig.event().is(Event::Record, kDisarming, 2));
    diag::clear(kDisarming, 1);
    CHECK(rig.event().is(Event::Cleared, kDisarming, 1));
    CHECK(rig.entry(kDisarming, 1)->state == kOccurred);
    CHECK(rig.entry(kDisarming, 2)->state == (kOccurred | kActive));
    CHECK_FALSE(rig.entry(kDisarming)); // the code without an instance never occurred
    CHECK(diag::activeErrorCount() == 1);
    CHECK(rig.quiet());
    diag::raise(kBlocking);
    CHECK(rig.event().is(Event::Record, kBlocking));
    CHECK(diag::activeErrorCount() == 1); // a warning isn't an error
}

// -- Counters --------------------------------------------------------------------

TEST_CASE("Diagnostics counters: an event carries the change since the last one and the total")
{
    Rig rig;
    rig.startAndBoot();
    diag::count(kCounter, 3);
    CHECK(rig.quiet()); // the period isn't over
    Rig::advanceMs(1000);
    checkCounter(rig.event(), kCounter, 3, 3);
    Rig::advanceMs(1000);
    CHECK(rig.quiet()); // nothing changed
    core_os::countDiag(kCounter, 2);
    diag::count(kCounter, 1, 9);
    Rig::advanceMs(1000);
    const auto e = rig.event();
    REQUIRE(e.kind == Event::CounterDelta);
    CHECK(e.timestamp_us == g_now_us.load());
    REQUIRE(e.counters.size() == 2);
    CHECK(e.counters[0].is(kCounter));
    CHECK(e.counters[0].delta == 2);
    CHECK(e.counters[0].total == 5);
    CHECK(e.counters[1].is(kCounter, 9));
    CHECK(e.counters[1].delta == 1);
    CHECK(e.counters[1].total == 1);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics counters: more changed counters than one event holds come in several")
{
    Rig rig;
    rig.startAndBoot();
    fillInstanceSlots();
    Rig::advanceMs(1000);
    std::set<uint8_t> instances;
    int events = 0;
    while (instances.size() < kInstanceSlots) {
        const auto e = rig.event();
        REQUIRE(e.kind == Event::CounterDelta);
        ++events;
        for (const auto &c : e.counters) {
            CHECK(c.delta == 1);
            CHECK(instances.insert(c.instance).second);
        }
    }
    CHECK(events > 1);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics counters: a new period takes effect while the reporter runs")
{
    Rig rig;
    rig.startAndBoot();
    core_os::setDiagTiming(core_os::DiagTiming::CounterPeriodMs, 5000);
    diag::count(kCounter, 1);
    Rig::advanceMs(4999);
    CHECK(rig.quiet());
    Rig::advanceMs(1);
    checkCounter(rig.event(), kCounter, 1, 1);
    diag::count(kCounter, 1);
    Rig::advanceMs(200);
    CHECK(rig.quiet());
    core_os::setDiagTiming(core_os::DiagTiming::CounterPeriodMs, 200);
    checkCounter(rig.event(), kCounter, 1, 2);
    CHECK(rig.quiet());
}

// -- A full record queue -----------------------------------------------------------

TEST_CASE("Diagnostics record queue: what is over its depth is dropped and counted")
{
    constexpr uint32_t kDepth = 16;
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    for (uint32_t i = 0; i <= kDepth; ++i) { diag::report(kRecord, 1, i, 0); }
    g_gate.open();
    for (uint32_t i = 0; i < kDepth; ++i) {
        const auto e = rig.event();
        CHECK(e.is(Event::Record, kRecord));
        CHECK(e.arg0 == i);
    }
    CHECK(rig.quiet());
    CHECK(rig.count(codes::diag::kRecordDropped) == 1);
    CHECK(rig.count(kRecord) == kDepth + 1); // the lost one still counts as an occurrence
}

TEST_CASE("Diagnostics record queue: tryReport() leaves a record that finds no room with its caller")
{
    Rig rig;
    rig.startAndBoot();
    CHECK(diag::tryReport(kWarning, 3, 4, 5));
    const auto e = rig.event();
    CHECK(e.is(Event::Record, kWarning));
    CHECK(e.raw_error == 3);
    CHECK(e.arg0 == 4);
    CHECK(e.arg1 == 5);
    rig.hold();
    for (uint32_t i = 0; i < 16; ++i) { diag::report(kRecord, 1, i, 0); }
    CHECK_FALSE(diag::tryReport(kWarning, 0, 0, 0));
    g_gate.open();
    for (uint32_t i = 0; i < 16; ++i) { CHECK(rig.event().is(Event::Record, kRecord)); }
    CHECK(rig.quiet());
    CHECK(rig.count(kWarning) == 1);
    CHECK(rig.count(codes::diag::kRecordDropped) == 0);
    // Not for a condition that has to be raised at once.
    CHECK_FALSE(diag::tryReport(kDisarming, 0, 0, 0));
    CHECK_FALSE(diag::disarmsActive());
}

// -- A full link ---------------------------------------------------------------------

TEST_CASE("Diagnostics on a full link: records wait and go out once each")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    rig.block();
    diag::report(kRecord, 1, 42, 0);
    diag::report(kWarning, 1, 43, 0);
    // Each pass tries the oldest one. Between two tries the reporter waits 100 ms.
    rig.letTry(1);
    Rig::advanceMs(99);
    rig.letTry(0);
    Rig::advanceMs(1);
    rig.letTry(1);
    rig.unblock();
    CHECK(rig.noneArrived());
    Rig::advanceMs(100);
    g_gate.open();
    const auto record = rig.event();
    CHECK(record.is(Event::Record, kRecord));
    CHECK(record.arg0 == 42);
    CHECK(rig.event().is(Event::Record, kWarning));
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics on a full link: a condition waits and goes out once")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    rig.block();
    diag::raise(kDisarming, 3);
    rig.letTry(1);
    rig.unblock();
    CHECK(rig.noneArrived());
    Rig::advanceMs(100);
    g_gate.open();
    CHECK(rig.event().is(Event::Record, kDisarming, 3));
    Rig::advanceMs(100);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics on a full link: a counter's change waits, grows and goes out once")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    rig.block();
    diag::count(kCounter, 5);
    for (int period = 0; period < 2; ++period) {
        Rig::advanceMs(1000);
        rig.letTry(1);
        diag::count(kCounter, 1);
    }
    rig.unblock();
    CHECK(rig.noneArrived());
    Rig::advanceMs(1000);
    g_gate.open();
    checkCounter(rig.event(), kCounter, 7, 7);
    Rig::advanceMs(1000);
    CHECK(rig.quiet());
}

TEST_CASE("Diagnostics on a full link: of two transitions the one that got out isn't sent again")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    rig.block(kPoolDepth - 1); // room for one
    diag::raise(kDisarming, 3);
    diag::clear(kDisarming, 3);
    rig.letTry(2);
    rig.unblock();
    Rig::advanceMs(100);
    g_gate.open();
    CHECK(rig.event().is(Event::Record, kDisarming, 3));
    CHECK(rig.event().is(Event::Cleared, kDisarming, 3));
    CHECK(rig.quiet());
}

// -- State bits ----------------------------------------------------------------------

TEST_CASE("Diagnostics state: occurred and active follow raise, clear and Clear")
{
    Rig rig;
    rig.startAndBoot();
    CHECK_FALSE(rig.entry(kBlocking));
    diag::raise(kBlocking);
    CHECK(rig.entry(kBlocking)->state == (kOccurred | kActive));
    diag::clear(kBlocking);
    CHECK(rig.entry(kBlocking)->state == kOccurred);
    CHECK(rig.query(kClear, {1}).result == kOk);
    CHECK(rig.entry(kBlocking)->state == 0); // still listed for its count
    diag::raise(kBlocking);
    CHECK(rig.query(kClear, {1}).result == kOk);
    CHECK(rig.entry(kBlocking)->state == kActive);
}

// -- Queries -------------------------------------------------------------------------

TEST_CASE("Diagnostics queries: one is answered at once, however long diag.poll_ms is")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    // The queries of hold() can have left a notification behind. One more pass uses it up.
    g_gate.open();
    g_gate.close();
    core_os::setDiagTiming(core_os::DiagTiming::PollMs, 600'000);
    diag::count(kCounter, 1);
    Rig::advanceMs(1000);
    g_gate.open();
    // A pass sends the counters after the records, so from here on it takes no more of these.
    checkCounter(rig.event(), kCounter, 1, 1);
    diag::report(kRecord, 1, 0, 0);
    std::this_thread::sleep_for(50ms); // five times the poll time of before
    CHECK(rig.noneArrived());
    CHECK(rig.query(kGetInfo).result == kOk);
    CHECK(rig.event().is(Event::Record, kRecord));
}

TEST_CASE("Diagnostics GetInfo: the boot, the uptime, the losses and the version")
{
    Rig rig;
    diag::ReporterConfig config;
    config.setBoot(3, 1, true);
    rig.start(config);
    CHECK(rig.event().kind == Event::Boot);
    diag::count(codes::diag::kRecordDropped, 5);
    diag::count(codes::diag::kEventTxDropped, 6);
    Rig::advanceMs(77);
    const auto answer = rig.query(kGetInfo);
    REQUIRE(answer.result == kOk);
    drivelink::protocol::wire::Reader in(answer.body.data(), answer.body.size());
    CHECK(in.readU8() == 0); // flags, reserved
    CHECK(in.readU64Le() == g_now_us.load());
    CHECK(in.readU8() == kResetReason);
    CHECK(in.readU8() == 3);
    CHECK(in.readU8() == 1);
    CHECK(in.readU8() == 1);
    CHECK(in.readU32Le() == 5);
    CHECK(in.readU32Le() == 6);
    std::string version(in.readU8(), '\0');
    for (auto &letter : version) { letter = static_cast<char>(in.readU8()); }
    CHECK(version == kVersion);
    CHECK(in.done());
}

TEST_CASE("Diagnostics GetEntries: every slot comes once, over several pages")
{
    Rig rig;
    rig.startAndBoot();
    fillInstanceSlots();
    diag::report(kRecord, 1, 0, 0);
    size_t pages = 0;
    const auto all = rig.entries(&pages);
    CHECK(pages > 1);
    CHECK(all.size() == kInstanceSlots + 1);
    std::set<std::tuple<uint8_t, uint16_t, uint8_t>> seen;
    for (const auto &e : all) {
        CHECK(e.count == 1);
        CHECK(e.state == kOccurred);
        CHECK(seen.emplace(e.source, e.code, e.instance).second);
    }
    CHECK(rig.query(kGetEntries, {254}).body == Payload{static_cast<uint8_t>(all.size()), 0xFF, 0}); // past the last slot
}

TEST_CASE("Diagnostics Clear: occurred bits, counts or both go, and an active condition stays")
{
    Rig rig;
    rig.startAndBoot();
    diag::raise(kDisarming, 1);
    diag::count(kCounter, 5);
    CHECK(rig.event().is(Event::Record, kDisarming, 1));
    Rig::advanceMs(1000);
    checkCounter(rig.event(), kCounter, 5, 5);
    SUBCASE("occurred")
    {
        CHECK(rig.query(kClear, {1}).result == kOk);
        CHECK(rig.entry(kDisarming, 1)->state == kActive);
        CHECK(rig.entry(kCounter)->state == 0);
        CHECK(rig.count(kDisarming, 1) == 1);
        CHECK(rig.count(kCounter) == 5);
        diag::count(kCounter, 2);
        Rig::advanceMs(1000);
        checkCounter(rig.event(), kCounter, 2, 7);
    }
    SUBCASE("counts")
    {
        CHECK(rig.query(kClear, {2}).result == kOk);
        CHECK(rig.entry(kDisarming, 1)->state == (kOccurred | kActive));
        CHECK(rig.entry(kCounter)->state == kOccurred);
        CHECK(rig.count(kDisarming, 1) == 0);
        CHECK(rig.count(kCounter) == 0);
        diag::count(kCounter, 2);
        Rig::advanceMs(1000);
        checkCounter(rig.event(), kCounter, 2, 2); // counted from zero again
    }
    SUBCASE("both")
    {
        CHECK(rig.query(kClear, {3}).result == kOk);
        const auto left = rig.entries();
        REQUIRE(left.size() == 1);
        CHECK(left[0].is(kDisarming, 1));
        CHECK(left[0].state == kActive);
        CHECK(left[0].count == 0);
    }
    CHECK(diag::disarmsActive());
    CHECK(rig.quiet()); // a Clear is no recovery
}

TEST_CASE("Diagnostics queries: an unknown or malformed one is answered as such and changes nothing")
{
    Rig rig;
    rig.startAndBoot();
    diag::report(kRecord, 1, 0, 0);
    CHECK(rig.event().is(Event::Record, kRecord));
    CHECK(rig.query(9).result == kNotSupported);
    CHECK(rig.query(kGetInfo, {0}).result == kInvalidArgument);
    CHECK(rig.query(kGetEntries).result == kInvalidArgument);
    CHECK(rig.query(kClear).result == kInvalidArgument);
    CHECK(rig.query(kClear, {3, 0}).result == kInvalidArgument);
    CHECK(rig.query(kClear, {4 | 3}).result == kInvalidArgument);
    // Without a readable header the operation is unknown too.
    rig.send({3, 77, kGetInfo});
    auto answer = rig.response(0);
    CHECK(answer.op == 0xFF);
    CHECK(answer.result == kInvalidArgument);
    rig.send({4, 78});
    answer = rig.response(78);
    CHECK(answer.op == 0xFF);
    CHECK(answer.result == kInvalidArgument);
    CHECK(rig.entry(kRecord)->state == kOccurred);
    CHECK(rig.count(kRecord) == 1);
}

TEST_CASE("Diagnostics queries: one of a connection that has closed has no effect")
{
    Rig rig;
    rig.startAndBoot();
    diag::report(kRecord, 1, 0, 0);
    CHECK(rig.event().is(Event::Record, kRecord));
    rig.hold();
    (void)rig.ask(kClear, {3});
    rig.host.lose();
    rig.host.reconnect();
    g_gate.open();
    CHECK(rig.count(kRecord) == 1); // response() checks that this query's answer is the next one
    CHECK_FALSE(rig.host.next(msg::kDiagQueryResponse, 0ms));
}

TEST_CASE("Diagnostics queries: one that finds the queue full is dropped and counted")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    const auto first = rig.ask(kGetInfo);
    const auto second = rig.ask(kGetInfo);
    (void)rig.ask(kClear, {3});
    g_gate.open();
    CHECK(rig.response(first).result == kOk);
    CHECK(rig.response(second).result == kOk);
    CHECK(rig.count(codes::diag::kQueryDropped) == 1);
}

TEST_CASE("Diagnostics queries: an answer that finds no buffer is lost and counted")
{
    Rig rig;
    rig.startAndBoot();
    rig.hold();
    rig.block();
    (void)rig.ask(kGetInfo);
    rig.letTry(2); // the check of the query's connection and the answer
    rig.unblock();
    g_gate.open();
    CHECK(rig.count(codes::diag::kEventTxDropped) == 1); // response() refuses the lost answer here
}

// -- Link errors -----------------------------------------------------------------------

TEST_CASE("Diagnostics link errors: a frame with a wrong CRC appears as a counter")
{
    Rig rig;
    rig.startAndBoot();
    const Payload query{4, 1, kGetInfo};
    std::vector<uint8_t> frame(drivelink::protocol::frameSize(query.size()));
    REQUIRE(drivelink::protocol::encodeFrame(frame.data(), frame.size(), msg::kDiagQuery, query.data(), query.size()) ==
            frame.size());
    for (uint32_t errors = 1; errors <= 2; ++errors) {
        auto broken = frame;
        broken.back() ^= 1U;
        rig.host.sendRaw(broken);
        CHECK(rig.quiet()); // the link has taken it in before the queries of quiet()
        Rig::advanceMs(1000);
        const auto e = rig.event();
        REQUIRE(e.kind == Event::CounterDelta);
        const auto crc = std::ranges::find_if(e.counters, [](const Counter &c) { return c.is(codes::uart_comm::kCrcError); });
        REQUIRE(crc != e.counters.end());
        CHECK(crc->delta == 1);
        CHECK(crc->total == errors);
    }
}

// -- The interlock ----------------------------------------------------------------------

TEST_CASE("Diagnostics safety: the disarm handler hears every occurrence of a code that disarms")
{
    Rig rig;
    rig.startAndBoot();
    Disarms disarms;
    core_os::setDiagDisarmHandler(&disarms, Disarms::note);
    diag::raise(kBlocking);
    diag::report(kRecord, 1, 0, 0);
    diag::count(kCounter, 1);
    CHECK(disarms.codes.empty());
    diag::raise(kDisarming, 1);
    diag::raise(kDisarming, 1); // also while it is active
    REQUIRE(disarms.codes.size() == 2);
    CHECK(disarms.codes[1].slot == kDisarming.slot);
    diag::clear(kDisarming, 1);
    CHECK(disarms.codes.size() == 2);
    core_os::setDiagDisarmHandler(nullptr, nullptr);
    diag::raise(kDisarming, 1);
    CHECK(disarms.codes.size() == 2);
}

TEST_CASE("Diagnostics safety: a condition that finds no slot still disarms and blocks ARM until it clears")
{
    Rig rig;
    rig.startAndBoot();
    fillInstanceSlots();
    Disarms disarms;
    diag::setDisarmHandler(&disarms, Disarms::note);
    diag::raise(kDisarming, 200);
    CHECK(disarms.codes.size() == 1);
    CHECK(diag::disarmsActive());
    CHECK(diag::blocksArm());
    CHECK(rig.count(codes::diag::kRecordDropped) == 1);
    diag::clear(kDisarming, 201); // another instance
    CHECK(diag::disarmsActive());
    diag::clear(kDisarming, 200);
    CHECK_FALSE(diag::disarmsActive());
    CHECK_FALSE(diag::blocksArm());
}

TEST_CASE("Diagnostics safety: blocksArm() and disarmsActive() follow raise and clear")
{
    Rig rig;
    CHECK_FALSE(core_os::diagBlocksArm());
    diag::report(kRecord, 1, 0, 0);
    CHECK_FALSE(core_os::diagBlocksArm());
    core_os::raiseDiag(kBlocking, 4);
    CHECK(core_os::diagBlocksArm());
    CHECK_FALSE(core_os::diagDisarmsActive());
    core_os::raiseDiag(kDisarming, 0);
    CHECK(core_os::diagDisarmsActive());
    core_os::clearDiag(kBlocking, 4);
    CHECK(core_os::diagBlocksArm()); // a condition that disarms blocks too
    core_os::clearDiag(kDisarming, 0);
    CHECK_FALSE(core_os::diagDisarmsActive());
    CHECK_FALSE(core_os::diagBlocksArm());
}
