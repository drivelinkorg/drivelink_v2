#include "reporter.hpp"

#include <string_view>

#include "build_info.hpp"
#include "diag.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "diag_protocol.hpp"

namespace vdev
{
namespace dp = diag::protocol;

Reporter::Reporter(Send send) : m_send(std::move(send))
{
    core_os::native::setDiagSinks(
        this, [](void *ctx, const auto &r) { static_cast<Reporter *>(ctx)->record(r); },
        [](void *, core_os::DiagCode, uint32_t, uint8_t) {}); // the slot table counts
}

Reporter::~Reporter() { core_os::native::setDiagSinks(nullptr, nullptr, nullptr); }

void Reporter::record(const core_os::native::RecordedReport &r)
{
    const auto slot = m_slots.resolve(r.code.slot, r.instance);
    std::lock_guard lock(m_mutex);
    if (slot >= 254 || m_count == m_records.size())
    {
        ++m_dropped;
        return;
    }
    m_records[(m_head + m_count) % m_records.size()] = Record{r, static_cast<uint64_t>(core_os::nowUs())};
    ++m_count;
}

void Reporter::sendBoot(const core::Core &core)
{
    const dp::BootEvent event{0, static_cast<uint8_t>(core_os::resetWasCrash() ? 1 : 0),
                              static_cast<uint8_t>(core.instanceCount()), static_cast<uint8_t>(core.instancesFailed()),
                              static_cast<uint8_t>(core.safeMode())};
    (void)send(dp::encodeBootEvent(m_sequence++, 0, event, m_event.data(), m_event.size()));
}

void Reporter::tick()
{
    const auto now = core_os::nowUs();
    sendLatched(now);
    std::lock_guard lock(m_mutex);
    sendRecorded();
    sendCounterDeltas(now);
}

void Reporter::sendLatched(int64_t now)
{
    // Records remain pending until queued. No unbounded recording vector.
    for (size_t slot = 0; slot < diag::detail::kRuntimeSlots; ++slot)
    {
        auto dirty = m_slots.takeDirty(slot);
        if (!dirty) { continue; }
        const auto &code = diag::kCodeTable[m_slots.codeSlot(slot)];
        const bool active = m_slots.read(slot).state & dp::kStateActive;
        for (const auto bit : {active ? 2U : 1U, active ? 1U : 2U})
        {
            if (!(dirty & bit)) { continue; }
            size_t n = 0;
            if (bit == 1)
            {
                const dp::RecordEvent ev{static_cast<uint64_t>(now), static_cast<uint8_t>(code.severity),
                                         static_cast<uint8_t>(code.source), m_slots.instance(slot), code.code, 0, 0, 0};
                n = dp::encodeRecordEvent(m_sequence, 0, ev, m_event.data(), m_event.size());
            }
            else
            {
                const dp::ClearedEvent ev{static_cast<uint64_t>(now), static_cast<uint8_t>(code.source), m_slots.instance(slot),
                                          code.code};
                n = dp::encodeClearedEvent(m_sequence, 0, ev, m_event.data(), m_event.size());
            }
            if (!send(n))
            {
                m_slots.markDirty(slot, dirty);
                break;
            }
            ++m_sequence;
            dirty &= ~bit;
        }
    }
}

// The next recorded event. Called with m_mutex held.
void Reporter::sendRecorded()
{
    const auto &oldest = m_records[m_head];
    if (m_count == 0 || !oldest) { return; }
    const auto &v = oldest->report;
    const dp::RecordEvent ev{oldest->timestamp,
                             static_cast<uint8_t>(v.code.severity),
                             static_cast<uint8_t>(v.code.source),
                             v.instance,
                             v.code.code,
                             v.err,
                             v.arg0,
                             v.arg1,
                             v.err ? dp::ErrorCategory::Fail : dp::ErrorCategory::Ok};
    if (!send(dp::encodeRecordEvent(m_sequence, 0, ev, m_event.data(), m_event.size()))) { return; }
    ++m_sequence;
    m_head = (m_head + 1) % m_records.size();
    --m_count;
}

// What the counters gained since the last report. Called with m_mutex held.
void Reporter::sendCounterDeltas(int64_t now)
{
    std::array<uint32_t, 254> counts{};
    for (size_t i = 0; i < counts.size(); ++i) { counts[i] = m_slots.read(i).count; }
    std::array<dp::CounterEntry, 64> entries{};
    std::array<uint8_t, 64> slots{};
    size_t cursor = 0;
    const auto n = diag::detail::collectCounterDeltas(diag::kCodeTable.data(), counts.data(), m_last.data(), counts.size(), cursor,
                                                      entries.data(), slots.data(), entries.size(), &m_slots);
    if (n == 0) { return; }
    if (!send(dp::encodeCounterDeltaEvent(m_sequence, 0, now, entries.data(), n, m_event.data(), m_event.size()))) { return; }
    ++m_sequence;
    for (size_t i = 0; i < n; ++i) { m_last[slots[i]] = counts[slots[i]]; }
}

std::vector<uint8_t> Reporter::answer(std::span<const uint8_t> query, const core::Core &core)
{
    dp::QueryHeader h;
    const uint8_t *body = nullptr;
    size_t length = 0, n = 0;
    std::array<uint8_t, 1024> bytes{};
    auto result = dp::ResultCode::InvalidArgument;
    if (dp::decodeQueryHeader(query.data(), query.size(), h, body, length))
    {
        if (h.subcommand == 1 && dp::decodeGetInfo(body, length))
        {
            dp::InfoBody info;
            info.uptime_us = core_os::nowUs();
            info.reset_reason = core_os::resetWasCrash() ? 1 : 0;
            info.instances_ok = static_cast<uint8_t>(core.instanceCount());
            info.instances_failed = static_cast<uint8_t>(core.instancesFailed());
            info.safe_mode = core.safeMode();
            {
                std::lock_guard lock(m_mutex);
                info.records_dropped = m_dropped;
            }
            info.events_tx_dropped = 0;
            info.version = drivelink::vdev::version();
            info.version_len = std::string_view(info.version).size();
            n = dp::encodeInfoBody(info, bytes.data(), bytes.size());
            result = dp::ResultCode::Ok;
        }
        else if (h.subcommand == 2)
        {
            uint8_t start = 0;
            if (dp::decodeGetEntries(body, length, start))
            {
                std::array<diag::detail::SlotSnapshot, 254> snapshots{};
                for (size_t i = 0; i < snapshots.size(); ++i) { snapshots[i] = m_slots.read(i); }
                std::array<dp::EntryState, 112> entries{};
                uint8_t total = 0, next = 255;
                const auto count = diag::detail::collectEntries(diag::kCodeTable.data(), snapshots.data(), snapshots.size(), start,
                                                                entries.data(), entries.size(), total, next, &m_slots);
                n = dp::encodeEntriesBody(total, next, entries.data(), count, bytes.data(), bytes.size());
                result = dp::ResultCode::Ok;
            }
        }
        else if (h.subcommand == 3)
        {
            uint8_t what = 0;
            if (dp::decodeClear(body, length, what))
            {
                if (what & 1) { m_slots.clearOccurred(); }
                if (what & 2)
                {
                    m_slots.resetCounts();
                    m_last.fill(0);
                }
                result = dp::ResultCode::Ok;
            }
        }
        else { result = dp::ResultCode::NotSupported; }
    }
    std::vector<uint8_t> reply(1024);
    reply.resize(dp::encodeQueryResponse(h, result, bytes.data(), n, reply.data(), reply.size()));
    return reply;
}

} // namespace vdev

// What CoreLink needs of the device's diag component.
namespace diag
{

void count(Code code, uint32_t n, uint8_t instance) { core_os::countDiag(code, n, instance); }

uint8_t activeErrorCount()
{
    const auto &slots = core_os::native::diagTable();
    unsigned n = 0;
    for (size_t i = 0; i < detail::kRuntimeSlots; ++i)
    {
        if (slots.allocated(i) && (slots.read(i).state & 2) && kCodeTable[slots.codeSlot(i)].severity == Severity::Error)
        {
            ++n;
        }
    }
    return static_cast<uint8_t>(n);
}

} // namespace diag
