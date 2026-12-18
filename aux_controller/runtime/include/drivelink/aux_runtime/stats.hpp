#pragma once

/// The aux's console stats lines (target README, "Console"), formatted
/// without allocation into the formatter's own buffer and handed to a
/// LineSink. Pure: the native tests check the lines against golden text.
///
/// The fields, their order and their spelling are a contract:
/// `host/test/aux_hil_bench.py` parses these lines. Three lines, in order:
///
///     aux link: cyc_good=… crc=… header=… epoch_mismatch=… mbx_good=…
///       mbx_err=… mbx_dup=… trips=… unexpected_packed=… mbx_out_of_order=…
///       mbx_dropped=… epoch=… wire_epoch=… switch=0|1 latched=0|1 wakes=…
///       max_service_us=…
///     aux control: ticks=… missed=… max_lateness_us=… timer_errors=…
///     aux driver: <driver counters as name=value> hal_write_err=…
///       hal_open_fail=… stack_free link=… stats=…
///
/// (each on one line).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/aux_runtime/adapters.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"

namespace drivelink::aux_runtime {

/// Everything one round of stats lines prints.
struct StatsInputs {
    LinkSnapshot snapshot;
    std::span<const NamedCounter> driver;
    uint32_t hal_write_errors = 0;
    uint32_t hal_open_failures = 0;
    uint32_t link_stack_free = 0;
    uint32_t stats_stack_free = 0;
};

class StatsFormatter {
public:
    /// Room for the longest line (the I2C driver line, all counters at
    /// 2^32 - 1, is under 500 bytes). A longer line is cut, never overrun.
    static constexpr size_t kLineBytes = 640;

    /// Write the three lines to `sink`.
    void write(const StatsInputs &in, LineSink &sink);

private:
    void begin();
    void append(const char *format, ...)
#if defined(__GNUC__)
        __attribute__((format(printf, 2, 3)))
#endif
        ;
    void flush(LineSink &sink);

    std::array<char, kLineBytes> m_line{};
    size_t m_len = 0;
};

} // namespace drivelink::aux_runtime
