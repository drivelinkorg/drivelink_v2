// The runtime's stats lines: golden text from a snapshot. The fields, their
// order and their spelling are what host/test/aux_hil_bench.py parses.

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "doctest.h"

#include "drivelink/aux_runtime/stats.hpp"

using namespace drivelink::aux_runtime;

namespace {

struct RecordingSink : LineSink {
    void writeLine(std::string_view line) override { lines.emplace_back(line); }
    std::vector<std::string> lines;
};

StatsInputs sampleInputs(std::span<const NamedCounter> driver)
{
    StatsInputs in;
    LinkSnapshot &s = in.snapshot;
    s.counters.cyclic_good = 1;
    s.counters.cyclic_crc_errors = 2;
    s.counters.cyclic_header_errors = 3;
    s.counters.cyclic_epoch_mismatches = 4;
    s.counters.mailbox_good = 5;
    s.counters.mailbox_errors = 6;
    s.counters.mailbox_duplicates = 7;
    s.counters.watchdog_trips = 8;
    s.stats.unexpected_packed = 9;
    s.stats.mailbox_out_of_order = 10;
    s.stats.mailbox_dropped = 11;
    s.active_epoch = 12;
    s.wire_epoch = 13;
    s.pending_switch = true;
    s.watchdog_tripped = false;
    s.wakes = 14;
    s.max_service_us = 15;
    s.control.ticks = 16;
    s.control.missed = 17;
    s.control.max_lateness_us = 18;
    s.timer_errors = 19;
    in.driver = driver;
    in.hal_write_errors = 20;
    in.hal_open_failures = 21;
    in.link_stack_free = 22;
    in.stats_stack_free = 23;
    return in;
}

} // namespace

TEST_CASE("runtime stats: the three lines match today's S3 text")
{
    const std::atomic<uint32_t> transfers{24};
    const std::atomic<uint32_t> nss_falls{25};
    const NamedCounter driver[] = {{"transfers", &transfers}, {"nss_falls", &nss_falls}};
    RecordingSink sink;
    StatsFormatter formatter;
    formatter.write(sampleInputs(driver), sink);

    REQUIRE(sink.lines.size() == 3);
    CHECK(sink.lines[0] == "aux link: cyc_good=1 crc=2 header=3 epoch_mismatch=4 mbx_good=5 mbx_err=6 mbx_dup=7 "
                           "trips=8 unexpected_packed=9 mbx_out_of_order=10 mbx_dropped=11 epoch=12 wire_epoch=13 "
                           "switch=1 latched=0 wakes=14 max_service_us=15");
    CHECK(sink.lines[1] == "aux control: ticks=16 missed=17 max_lateness_us=18 timer_errors=19");
    CHECK(sink.lines[2] == "aux driver: transfers=24 nss_falls=25 hal_write_err=20 hal_open_fail=21 "
                           "stack_free link=22 stats=23");
}

TEST_CASE("runtime stats: no driver counters, and the largest values fit")
{
    RecordingSink sink;
    StatsFormatter formatter;
    StatsInputs in = sampleInputs({});
    in.snapshot.watchdog_tripped = true;
    in.snapshot.pending_switch = false;
    formatter.write(in, sink);
    REQUIRE(sink.lines.size() == 3);
    CHECK(sink.lines[2] == "aux driver: hal_write_err=20 hal_open_fail=21 stack_free link=22 stats=23");
    CHECK(sink.lines[0].find(" switch=0 latched=1 ") != std::string::npos);

    // Every counter at 2^32 - 1 and a long driver list: no line is cut.
    constexpr uint32_t kMax = 0xFFFFFFFFU;
    const std::atomic<uint32_t> big{kMax};
    const NamedCounter driver[] = {{"transfers", &big},    {"addressed", &big}, {"short", &big},
                                   {"overlong", &big},     {"rx_overflow", &big}, {"tx_underrun", &big},
                                   {"clock_stretch", &big}, {"bus_errors", &big}, {"start_estimates", &big}};
    StatsInputs worst = sampleInputs(driver);
    auto &c = worst.snapshot.counters;
    c.cyclic_good = c.cyclic_crc_errors = c.cyclic_header_errors = c.cyclic_epoch_mismatches = kMax;
    c.mailbox_good = c.mailbox_errors = c.mailbox_duplicates = c.watchdog_trips = kMax;
    worst.snapshot.wakes = worst.snapshot.max_service_us = kMax;
    worst.hal_write_errors = worst.hal_open_failures = kMax;
    sink.lines.clear();
    formatter.write(worst, sink);
    REQUIRE(sink.lines.size() == 3);
    CHECK(sink.lines[0].size() < StatsFormatter::kLineBytes - 1U);
    CHECK(sink.lines[0].ends_with(" max_service_us=4294967295"));
    CHECK(sink.lines[2].size() < StatsFormatter::kLineBytes - 1U);
    CHECK(sink.lines[2].ends_with(" stats=23"));
}
