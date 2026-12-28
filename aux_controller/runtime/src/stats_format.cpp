#include "drivelink/aux_runtime/stats.hpp"

#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <string_view>

namespace drivelink::aux_runtime {

void StatsFormatter::begin() { m_len = 0; }

void StatsFormatter::append(const char *format, ...)
{
    if (m_len + 1U >= m_line.size()) {
        return;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-init-variables): va_start initializes it on the next line; va_list is a pointer on Windows
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(m_line.data() + m_len, m_line.size() - m_len, format, args);
    va_end(args);
    if (n > 0) {
        const size_t room = m_line.size() - m_len - 1U;
        m_len += static_cast<size_t>(n) < room ? static_cast<size_t>(n) : room;
    }
}

void StatsFormatter::flush(LineSink &sink) { sink.writeLine(std::string_view(m_line.data(), m_len)); }

void StatsFormatter::write(const StatsInputs &in, LineSink &sink)
{
    const LinkSnapshot &s = in.snapshot;
    const auto &c = s.counters;
    begin();
    append("aux link: cyc_good=%" PRIu32 " crc=%" PRIu32 " header=%" PRIu32 " epoch_mismatch=%" PRIu32
           " mbx_good=%" PRIu32 " mbx_err=%" PRIu32 " mbx_dup=%" PRIu32 " trips=%" PRIu32,
           c.cyclic_good, c.cyclic_crc_errors, c.cyclic_header_errors, c.cyclic_epoch_mismatches, c.mailbox_good,
           c.mailbox_errors, c.mailbox_duplicates, c.watchdog_trips);
    append(" unexpected_packed=%" PRIu32 " mbx_out_of_order=%" PRIu32 " mbx_dropped=%" PRIu32, s.stats.unexpected_packed,
           s.stats.mailbox_out_of_order, s.stats.mailbox_dropped);
    append(" epoch=%u wire_epoch=%u switch=%d latched=%d wakes=%" PRIu32 " max_service_us=%" PRIu32,
           static_cast<unsigned>(s.active_epoch), static_cast<unsigned>(s.wire_epoch), s.pending_switch ? 1 : 0,
           s.watchdog_tripped ? 1 : 0, s.wakes, s.max_service_us);
    flush(sink);

    begin();
    append("aux control: ticks=%" PRIu32 " missed=%" PRIu32 " max_lateness_us=%" PRIu32 " timer_errors=%" PRIu32,
           s.control.ticks, s.control.missed, s.control.max_lateness_us, s.timer_errors);
    flush(sink);

    begin();
    append("aux driver:");
    for (const NamedCounter &n : in.driver) {
        append(" %s=%" PRIu32, n.name, n.value->load(std::memory_order_relaxed));
    }
    append(" hal_write_err=%" PRIu32 " hal_open_fail=%" PRIu32 " stack_free link=%" PRIu32 " stats=%" PRIu32,
           in.hal_write_errors, in.hal_open_failures, in.link_stack_free, in.stats_stack_free);
    flush(sink);
}

} // namespace drivelink::aux_runtime
