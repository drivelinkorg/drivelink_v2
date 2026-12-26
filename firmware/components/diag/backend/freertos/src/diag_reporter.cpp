#include "diag_reporter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <variant>

#include "diag.hpp"
#include "diag_internal.hpp"
#include "diag_platform.hpp"
#include "diag_platform_config.hpp"
#include "diag_protocol.hpp"
#include "stoppable_task.hpp"
#include "tick_util.hpp"
#include "drivelink/link.hpp"
#include "rtos_sync.hpp"

namespace diag {
namespace link = drivelink::link;

uint32_t ReporterConfig::defaultStackSize() { return platform::kTaskStack; }
uint32_t ReporterConfig::defaultPriority() { return platform::kTaskPriority; }

namespace {

constexpr size_t kMaxPayload = platform::kMaxPayload;
using QueryFrame = link::FrameBuffer<kMaxPayload>;
static_assert(kMaxPayload >= protocol::kMaxFixedEventSize,
              "the link payload is too small for a diag Record event");
static_assert(kMaxPayload >= protocol::kMaxInfoResponseSize,
              "the link payload is too small for the diag GetInfo response");
static_assert(detail::kRuntimeSlots < protocol::kNoNextPage, "slot indices must stay below the GetEntries end marker");

// Never more entries than slots: with 1024-byte frames a page could list 127
// entries, but only detail::kRuntimeSlots exist.
constexpr size_t kMaxCounterEntries = std::min(protocol::maxCounterEntries(kMaxPayload), detail::kRuntimeSlots);
constexpr size_t kMaxPageEntries = std::min(protocol::maxEntriesPerPage(kMaxPayload), detail::kRuntimeSlots);
/// The entries of one GetEntries page.
using EntryPage = std::array<protocol::EntryState, kMaxPageEntries>;
/// One CounterDelta event: its entries and the slot of each.
struct CounterPage {
    std::array<protocol::CounterEntry, kMaxCounterEntries> entries{};
    std::array<uint8_t, kMaxCounterEntries> slots{};
};

constexpr size_t kMaxResponseBody = kMaxPayload - protocol::kQueryResponseHeaderSize;

/// After a failed event send (UART TX queue full), wait this long before
/// trying again, so a congested link isn't hammered every poll.
constexpr int64_t kTxBackoffUs = int64_t{100} * 1000;

bool inRange(uint8_t value, uint8_t lo, uint8_t hi)
{
    return value >= lo && value <= hi;
}

} // namespace

struct Reporter::Impl {
    Impl(link::Link &uart_in, const ReporterConfig &config_in) : uart(uart_in), config(config_in) {}

    link::Link &uart;
    const ReporterConfig config;
    std::array<uint8_t, platform::kQueryQueueDepth * QueryFrame::storage_bytes> query_storage{};
    rtos_util::Queue query_queue{query_storage, QueryFrame::storage_bytes};
    link::CallbackRegistration query_registration;
    rtos_util::StoppableTask task;
    bool valid = false;
    std::atomic<bool> progressed{false};

    // Reporter-task state only.
    uint16_t seq = 0;
    bool boot_pending = true;
    int64_t tx_backoff_until_us = 0;
    std::array<uint32_t, detail::kRuntimeSlots> last_sent{};
    std::array<detail::SlotSnapshot,detail::kRuntimeSlots> snaps{};
    std::array<uint32_t,detail::kRuntimeSlots> now{};
    link::ErrorCounters uart_last{};

    // Reporter-task buffers, each about MAX_PAYLOAD (1 KB). They live here,
    // allocated once with the Impl, not on the task's stack. tx_buf holds one
    // outgoing payload at a time (an event, or a query response).
    QueryFrame query_frame{};
    std::array<uint8_t, kMaxResponseBody> resp_body{};
    std::array<uint8_t, kMaxPayload> tx_buf{};
    // The entries being collected, up to 1.8 KB. A page and an event are never built at the same
    // time, so they share the memory; each use starts with emplace(), which clears it.
    std::variant<EntryPage, CounterPage> page{};

    void onQueryFrame(const link::RxFrame &frame);
    void taskLoop();

    bool sendEvent(const uint8_t *payload, size_t len);
    void sendBoot();
    void drainEvents();
    void drainLatched();
    void handleQueries();
    void handleQuery(const QueryFrame &frame);
    size_t encodeInfo(uint8_t *out, size_t cap) const;
    size_t encodeEntriesPage(uint8_t start, uint8_t *out, size_t cap);
    void applyClear(uint8_t what);
    void foldUartCounters();
    void sendCounterDeltas();
};

// ── Construction / destruction ──────────────────────────────────────────

Reporter::Reporter(link::Link &uart, const ReporterConfig &config)
    : m_impl(std::make_unique<Impl>(uart, config))
{
    init();
    Impl &d = *m_impl;

    if (!uart.isValid() || uart.maxPayload() != kMaxPayload) {
        return;
    }
    if (!inRange(config.event_msg_type, 0xC0, 0xFE) || !inRange(config.query_msg_type, 0x01, 0x3F) ||
        !inRange(config.query_response_msg_type, 0x40, 0x7F)) {
        return;
    }

    Impl *const impl = &d;
    const auto registered = uart.registerCallback(
        config.query_msg_type, [impl](const link::RxFrame &frame) { impl->onQueryFrame(frame); },
        d.query_registration);
    if (registered != link::Result::Ok) {
        return;
    }

    const auto ret = d.task.start("diag", config.task_stack_size, config.task_priority, [impl]() { impl->taskLoop(); });
    if (ret != 0) {
        d.query_registration.reset();
        return;
    }

    d.valid = true;
}

Reporter::~Reporter()
{
    if (!m_impl) {
        return;
    }
    m_impl->query_registration.reset();
    m_impl->task.stop();
}

bool Reporter::hasProgressed() const
{
    return m_impl && m_impl->progressed.load(std::memory_order_acquire);
}

size_t Reporter::ramBytes()
{
    return sizeof(Impl) + platform::kTaskStack;
}

bool Reporter::isValid() const
{
    return m_impl && m_impl->valid;
}

// ── RX task ─────────────────────────────────────────────────────────────

void Reporter::Impl::onQueryFrame(const link::RxFrame &frame)
{
    // RX task: hand off without blocking.
    if (!query_queue.send(frame.storage)) {
        DIAG_COUNT(codes::diag::kQueryDropped);
        return;
    }
    task.notify();
}

// ── Reporter task ───────────────────────────────────────────────────────

void Reporter::Impl::taskLoop()
{
    int64_t last_scan_us = static_cast<int64_t>(platform::nowUs());

    while (!task.stopRequested()) {
        const int64_t now_us = static_cast<int64_t>(platform::nowUs());
        if (now_us >= tx_backoff_until_us) {
            if (boot_pending) {
                sendBoot();
            }
            if (!boot_pending) {
                drainEvents();
                drainLatched();
            }
        }

        handleQueries();

        // Both periods are live settings: read again on every pass.
        const int64_t period_us = static_cast<int64_t>(counterPeriodMs()) * 1000;
        if (now_us - last_scan_us >= period_us) {
            foldUartCounters();
            if (now_us >= tx_backoff_until_us) {
                sendCounterDeltas();
            }
            last_scan_us += period_us;
            if (now_us - last_scan_us >= period_us) {
                last_scan_us = now_us; // fell behind, or the period got shorter
            }
        }

        progressed.store(true, std::memory_order_release);
        // Woken early by a query (notify) or by stop().
        (void)ulTaskNotifyTake(pdTRUE, rtos_util::msToTicksCeil(pollMs()));
    }
}

bool Reporter::Impl::sendEvent(const uint8_t *payload, size_t len)
{
    if (len == 0U || len > kMaxPayload) {
        return false;
    }
    if (uart.sendEvent(config.event_msg_type, payload, len) != link::Result::Ok) {
        tx_backoff_until_us = static_cast<int64_t>(platform::nowUs()) + kTxBackoffUs;
        return false;
    }
    ++seq; // only frames that left are numbered, so a gap means loss on the link
    return true;
}

void Reporter::Impl::sendBoot()
{
    protocol::BootEvent ev{};
    ev.timestamp_us = detail::wallClockUs();
    ev.reset_reason = platform::resetReason();
    ev.instances_ok=config.instances_ok;ev.instances_failed=config.instances_failed;ev.safe_mode=config.safe_mode;

    const size_t len = protocol::encodeBootEvent(seq, detail::currentFlags(), ev, tx_buf.data(), tx_buf.size());
    if (sendEvent(tx_buf.data(), len)) {
        boot_pending = false;
    }
}

void Reporter::Impl::drainEvents()
{
    // Bounded: at most one queue's worth per pass.
    for (size_t i = 0; i < platform::kRecordQueueDepth; ++i) {
        detail::QueuedEvent ev{};
        if (!detail::peekEvent(ev)) {
            return;
        }
        if (ev.slot >= detail::kRuntimeSlots) {
            detail::popEvent();
            continue;
        }
        const Code &code = kCodeTable[detail::table().codeSlot(ev.slot)];

        uint8_t *buf = tx_buf.data();
        const size_t cap = tx_buf.size();
        size_t len = 0;
        if (ev.kind == detail::QueuedKind::Record) {
            protocol::RecordEvent rec{};
            rec.timestamp_us = ev.timestamp_us;
            rec.severity = static_cast<uint8_t>(code.severity);
            rec.source = static_cast<uint8_t>(code.source);
            rec.instance = detail::table().instance(ev.slot);
            rec.code = code.code;
            rec.raw_error = ev.raw_error;
            rec.error_category = platform::errorCategory(ev.raw_error);
            rec.arg0 = ev.arg0;
            rec.arg1 = ev.arg1;
            len = protocol::encodeRecordEvent(seq, ev.flags, rec, buf, cap);
        } else {
            protocol::ClearedEvent clr{};
            clr.timestamp_us = ev.timestamp_us;
            clr.source = static_cast<uint8_t>(code.source);
            clr.instance = detail::table().instance(ev.slot);
            clr.code = code.code;
            len = protocol::encodeClearedEvent(seq, ev.flags, clr, buf, cap);
        }

        if (!sendEvent(buf, len)) {
            return; // TX queue full: keep the event queued and retry later
        }
        detail::popEvent();
    }
}

void Reporter::Impl::drainLatched() {
    auto &table = detail::table();
    for (size_t slot = 0; slot < detail::kRuntimeSlots; ++slot) {
        auto dirty = table.takeDirty(slot);
        if (!dirty) { continue; }
        const auto &code = kCodeTable[table.codeSlot(slot)];
        const auto now_us = detail::wallClockUs();
        const bool active = table.read(slot).state & protocol::kStateActive;
        // Coalesce repeated occurrences, retaining both transitions when a
        // raise and recovery happen before the reporter wakes (watchdog).
        for (const auto bit : {active ? 2U : 1U, active ? 1U : 2U}) {
            if (!(dirty & bit)) { continue; }
            size_t len = 0;
            if (bit == 1) {
                protocol::RecordEvent ev{}; ev.timestamp_us = now_us;
                ev.severity = static_cast<uint8_t>(code.severity); ev.source = static_cast<uint8_t>(code.source);
                ev.instance = table.instance(slot); ev.code = code.code;
                len = protocol::encodeRecordEvent(seq, 0, ev, tx_buf.data(), tx_buf.size());
            } else {
                protocol::ClearedEvent ev{}; ev.timestamp_us = now_us;
                ev.source = static_cast<uint8_t>(code.source); ev.instance = table.instance(slot); ev.code = code.code;
                len = protocol::encodeClearedEvent(seq, 0, ev, tx_buf.data(), tx_buf.size());
            }
            if (!sendEvent(tx_buf.data(), len)) { table.markDirty(slot, dirty); return; }
            dirty &= ~bit;
        }
    }
}

void Reporter::Impl::handleQueries()
{
    for (size_t i = 0; i < platform::kQueryQueueDepth; ++i) {
        if (!query_queue.receive(&query_frame)) {
            return;
        }
        if (uart.connectionOpen(query_frame.header.connection)) { handleQuery(query_frame); }
    }
}

void Reporter::Impl::handleQuery(const QueryFrame &frame)
{
    protocol::QueryHeader header{};
    const uint8_t *body = nullptr;
    size_t body_len = 0;
    protocol::ResultCode result = protocol::ResultCode::InvalidArgument;
    size_t resp_body_len = 0;

    if (protocol::decodeQueryHeader(frame.payload.data(), frame.header.len, header, body, body_len)) {
        switch (static_cast<protocol::QuerySubcommand>(header.subcommand)) {
            case protocol::QuerySubcommand::GetInfo:
                if (protocol::decodeGetInfo(body, body_len)) {
                    resp_body_len = encodeInfo(resp_body.data(), resp_body.size());
                    result = protocol::ResultCode::Ok;
                }
                break;
            case protocol::QuerySubcommand::GetEntries: {
                uint8_t start = 0;
                if (protocol::decodeGetEntries(body, body_len, start)) {
                    resp_body_len = encodeEntriesPage(start, resp_body.data(), resp_body.size());
                    result = protocol::ResultCode::Ok;
                }
                break;
            }
            case protocol::QuerySubcommand::Clear: {
                uint8_t what = 0;
                if (protocol::decodeClear(body, body_len, what)) {
                    if (!uart.connectionOpen(frame.header.connection)) { return; }
                    applyClear(what);
                    result = protocol::ResultCode::Ok;
                }
                break;
            }
            default:
                result = protocol::ResultCode::NotSupported;
                break;
        }
    }

    const size_t len = protocol::encodeQueryResponse(header, result, resp_body.data(), resp_body_len, tx_buf.data(),
                                                     tx_buf.size());
    if (len == 0U || uart.sendResponse(frame.header, config.query_response_msg_type, tx_buf.data(), len) != link::Result::Ok) {
        DIAG_COUNT(codes::diag::kEventTxDropped);
    }
}

size_t Reporter::Impl::encodeInfo(uint8_t *out, size_t cap) const
{
    const std::string_view version = platform::firmwareVersion();
    detail::SlotTable &table = detail::table();

    protocol::InfoBody info{};
    info.flags = detail::currentFlags();
    info.uptime_us = static_cast<uint64_t>(static_cast<int64_t>(platform::nowUs()));
    info.reset_reason = platform::resetReason();
    info.instances_ok=config.instances_ok;info.instances_failed=config.instances_failed;info.safe_mode=config.safe_mode;
    info.records_dropped = table.read(codes::diag::kRecordDropped.slot).count;
    info.events_tx_dropped = table.read(codes::diag::kEventTxDropped.slot).count;
    info.version = version.data();
    info.version_len = version.size();
    return protocol::encodeInfoBody(info, out, cap);
}

size_t Reporter::Impl::encodeEntriesPage(uint8_t start, uint8_t *out, size_t cap)
{

    const detail::SlotTable &table = detail::table();
    for (size_t slot = 0; slot < detail::kRuntimeSlots; ++slot) {
        snaps[slot] = table.read(slot);
    }

    EntryPage &entries = page.emplace<EntryPage>();
    uint8_t total = 0;
    uint8_t next = protocol::kNoNextPage;
    const size_t n = detail::collectEntries(kCodeTable.data(), snaps.data(), detail::kRuntimeSlots, start, entries.data(),
                                            entries.size(), total, next, &table);
    return protocol::encodeEntriesBody(total, next, entries.data(), n, out, cap);
}

void Reporter::Impl::applyClear(uint8_t what)
{
    detail::SlotTable &table = detail::table();
    if ((what & protocol::kClearOccurred) != 0U) {
        table.clearOccurred();
    }
    if ((what & protocol::kClearCounts) != 0U) {
        table.resetCounts();
        last_sent.fill(0U);
    }
}

void Reporter::Impl::foldUartCounters()
{
    // getErrorCounters() is cumulative since the link started; fold in the
    // change since the last read. uart_last starts at zero, so link errors
    // from before the reporter started are counted too.
    const link::ErrorCounters counters = uart.getErrorCounters();
    detail::SlotTable &table = detail::table();
    auto fold = [&table](const Code &code, uint32_t value, uint32_t &last) {
        table.add(code.slot, value - last);
        last = value;
    };
    fold(codes::uart_comm::kStreamSkipped, counters.stream_skipped, uart_last.stream_skipped);
    fold(codes::uart_comm::kCrcError, counters.crc_errors, uart_last.crc_errors);
    fold(codes::uart_comm::kPartialFrame, counters.timeouts, uart_last.timeouts);
    fold(codes::uart_comm::kFrameOrParityError, counters.uart_errors, uart_last.uart_errors);
    fold(codes::uart_comm::kRxOverflow, counters.overflows, uart_last.overflows);
    fold(codes::uart_comm::kLengthError, counters.length_errors, uart_last.length_errors);
    fold(codes::uart_comm::kDiscardedBytes, counters.discarded_bytes, uart_last.discarded_bytes);
    fold(codes::uart_comm::kHeaderCrcError, counters.header_crc_errors, uart_last.header_crc_errors);
}

void Reporter::Impl::sendCounterDeltas()
{

    const detail::SlotTable &table = detail::table();
    for (size_t slot = 0; slot < detail::kRuntimeSlots; ++slot) {
        now[slot] = table.read(slot).count;
    }

    size_t cursor = 0;
    for (;;) {
        auto &[entries, slots] = page.emplace<CounterPage>();
        const size_t n = detail::collectCounterDeltas(kCodeTable.data(), now.data(), last_sent.data(), detail::kRuntimeSlots,
                                                      cursor, entries.data(), slots.data(), entries.size(), &table);
        if (n == 0U) {
            return;
        }

        const size_t len = protocol::encodeCounterDeltaEvent(seq, detail::currentFlags(), detail::wallClockUs(),
                                                             entries.data(), n, tx_buf.data(), tx_buf.size());
        if (!sendEvent(tx_buf.data(), len)) {
            return; // retried at the next period, with the deltas accumulated
        }
        for (size_t i = 0; i < n; ++i) {
            last_sent[slots[i]] = now[slots[i]];
        }
    }
}

} // namespace diag
