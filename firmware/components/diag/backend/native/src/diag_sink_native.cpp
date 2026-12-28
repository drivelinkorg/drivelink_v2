// core_os's diag sink natively (core_os/diag_sink.hpp): it records the calls
// for the tests, or hands them to the vdev's bounded sinks, over the same slot
// table and disarm observer as the device's backend.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "core_os/diag_sink.hpp"
#include "core_os/native_diag.hpp"
#include "diag_observer.hpp"
#include "diag_table.hpp"

namespace core_os {

namespace {

struct DiagRecord {
    // Preallocated, so a report from a real-time tick (a module's record on
    // a session transition) does not allocate; resetRecordedDiag() keeps the
    // capacity. A test that records more between resets grows it.
    DiagRecord() { reports.reserve(4096); }
    std::mutex mutex;
    std::vector<native::RecordedReport> reports;
    struct Counter { std::atomic<uint32_t> identity{0}; std::atomic<uint64_t> value{0}; };
    std::array<Counter, 2048> counters{};
};
void *s_diag_ctx=nullptr;
native::ReportSink s_report_sink=nullptr;
native::CountSink s_count_sink=nullptr;
diag::detail::SlotTable s_diag_table;
diag::detail::DisarmObserver s_diag_observer;
std::array<std::atomic<uint32_t>, 2> s_diag_timing{};

DiagRecord &diagRecord()
{
    static DiagRecord record;
    return record;
}

uint32_t key(DiagCode code, uint8_t instance = 255)
{
    return (static_cast<uint32_t>(code.source) << 24U) | (static_cast<uint32_t>(code.code) << 8U) | instance;
}

} // namespace

void reportDiag(DiagCode code, Err err, uint32_t arg0, uint32_t arg1, uint8_t instance)
{
    const auto slot = s_diag_table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) { s_diag_table.safetyOverflow(code,instance); }
    s_diag_table.raise(slot, code.clears);
    s_diag_observer.notify(code);
    if(s_report_sink) { s_report_sink(s_diag_ctx,{code,err,arg0,arg1,instance});return; }
    DiagRecord &r = diagRecord();
    std::lock_guard<std::mutex> lock(r.mutex);
    r.reports.push_back({code, err, arg0, arg1, instance});
}

void countDiag(DiagCode code, uint32_t n, uint8_t instance)
{
    if (!n) { return; }
    s_diag_table.add(s_diag_table.resolve(code.slot, instance), n);
    s_diag_observer.notify(code);
    if(s_count_sink) { s_count_sink(s_diag_ctx,code,n,instance);return; }
    DiagRecord &r = diagRecord();
    const uint32_t identity = key(code, instance);
    for (auto &counter : r.counters) {
        uint32_t expected = 0;
        if (counter.identity.load(std::memory_order_relaxed) == identity ||
            counter.identity.compare_exchange_strong(expected, identity, std::memory_order_relaxed) || expected == identity) {
            counter.value.fetch_add(n, std::memory_order_relaxed); return;
        }
    }
}

void raiseDiag(DiagCode code, uint8_t instance) {
    const auto slot = s_diag_table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) { s_diag_table.safetyOverflow(code,instance); }
    if (s_diag_table.latch(slot)) { s_diag_table.markDirty(slot); }
    s_diag_observer.notify(code);
}
void clearDiag(DiagCode code, uint8_t instance) {
    const auto slot = s_diag_table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) { s_diag_table.safetyOverflow(code,instance,false); return; }
    if (s_diag_table.clearActive(slot)) { s_diag_table.markDirty(slot, 2); }
}
void setDiagTiming(DiagTiming which, uint32_t value) { s_diag_timing.at(static_cast<size_t>(which)).store(value); }
bool diagBlocksArm() { return s_diag_table.activeSafety(false); }
bool diagDisarmsActive() { return s_diag_table.activeSafety(true); }
void setDiagDisarmHandler(void *ctx, DiagDisarmFn fn) {
    s_diag_observer.disable();
    while (!s_diag_observer.idle()) { std::this_thread::yield(); }
    if (fn) { s_diag_observer.install(ctx, fn); }
}

namespace native {

diag::detail::SlotTable &diagTable() { return s_diag_table; }
uint32_t diagTiming(DiagTiming which) { return s_diag_timing.at(static_cast<size_t>(which)).load(); }

void setDiagSinks(void *ctx,ReportSink report,CountSink count) { s_diag_ctx=ctx;s_report_sink=report;s_count_sink=count; }

std::vector<RecordedReport> recordedReports()
{
    DiagRecord &r = diagRecord();
    std::lock_guard<std::mutex> lock(r.mutex);
    return r.reports;
}

size_t reportCount(DiagCode code)
{
    DiagRecord &r = diagRecord();
    std::lock_guard<std::mutex> lock(r.mutex);
    size_t n = 0;
    for (const RecordedReport &rep : r.reports) {
        if (key(rep.code) == key(code)) {
            ++n;
        }
    }
    return n;
}

uint64_t counterTotal(DiagCode code, uint8_t instance)
{
    // countDiag() takes the first free entry, so a free one ends the search. A test that
    // polls a counter that nothing counted would otherwise read the whole array each time.
    // That needs resetRecordedDiag() to run while nothing counts: during a countDiag() it
    // could leave a free entry before a used one, whose count this would then miss.
    const uint32_t wanted = key(code, instance);
    for (const auto &counter : diagRecord().counters) {
        const uint32_t identity = counter.identity.load();
        if (identity == wanted) { return counter.value.load(); }
        if (identity == 0) { break; }
    }
    return 0;
}

void resetRecordedDiag()
{
    DiagRecord &r = diagRecord();
    std::lock_guard<std::mutex> lock(r.mutex);
    r.reports.clear();
    for (auto &counter : r.counters) { counter.value.store(0); counter.identity.store(0); }
    s_diag_table.clearOccurred(); s_diag_table.resetCounts();
    s_diag_table.resetSafetyOverflow();
    for (size_t slot = 0; slot < diag::detail::kRuntimeSlots; ++slot) {
        s_diag_table.clearActive(slot); (void)s_diag_table.takeDirty(slot);
    }
}

} // namespace native

} // namespace core_os
