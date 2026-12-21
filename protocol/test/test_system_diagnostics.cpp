#include "doctest.h"
#include "drivelink/protocol/system_diagnostics.hpp"
#include <array>
#include <string_view>

using namespace drivelink::protocol;

namespace {
TaskStats roundTrip(const TaskStats &row, bool &ok)
{
    std::array<uint8_t, 16> bytes{};
    wire::Writer w(bytes.data(), bytes.size());
    writeTaskStats(w, row);
    REQUIRE(w.size() == 11);
    wire::Reader r(bytes.data(), w.size());
    TaskStats out;
    ok = readTaskStats(r, out);
    return out;
}
} // namespace

TEST_CASE("task kinds classify fixed tasks explicitly and keep their wire numbers")
{
    CHECK(static_cast<uint8_t>(TaskKind::Loop) == 6);
    CHECK(static_cast<uint8_t>(TaskKind::UsbService) == 7);
    CHECK(static_cast<uint8_t>(TaskKind::Watchdog) == 8);
    CHECK(kTaskKindCount == 9);
    CHECK(kMaxTaskStats == kMaxFixedTaskStats + kMaxLoopTaskStats);
    CHECK(kMaxFixedTaskStats == 8);
    CHECK_FALSE(isFixedTask(TaskKind::Loop));
    CHECK(isFixedTask(TaskKind::UsbService));
    CHECK(isFixedTask(TaskKind::Watchdog));
    CHECK_FALSE(isKnownTask(static_cast<TaskKind>(9)));
    CHECK_FALSE(isFixedTask(static_cast<TaskKind>(255)));
    CHECK(std::string_view(taskKindName(TaskKind::LinkRx)) == "link_rx");
    CHECK(std::string_view(taskKindName(TaskKind::UsbService)) == "usb_service");
    CHECK(std::string_view(taskKindName(static_cast<TaskKind>(200))) == "unknown");
}

TEST_CASE("task stats rows round-trip every kind and refuse unknown or mismatched rows")
{
    for (uint8_t k = 0; k < kTaskKindCount; ++k) {
        const auto kind = static_cast<TaskKind>(k);
        const TaskStats row{kind, kind == TaskKind::Loop ? uint8_t{19} : uint8_t{255}, 1234, {0, 0, 0, -1, 0}};
        bool ok = false;
        const auto out = roundTrip(row, ok);
        CHECK(ok);
        CHECK(out.kind == kind);
        CHECK(out.loop == row.loop);
        CHECK(out.free_stack == 1234);
        CHECK(out.placement.effective == -1);
    }
    bool ok = true;
    (void)roundTrip({static_cast<TaskKind>(9), 255, 0, {}}, ok);
    CHECK_FALSE(ok);
    (void)roundTrip({static_cast<TaskKind>(255), 255, 0, {}}, ok);
    CHECK_FALSE(ok);
    (void)roundTrip({TaskKind::Loop, 255, 0, {}}, ok);
    CHECK_FALSE(ok);
    (void)roundTrip({TaskKind::UsbService, 3, 0, {}}, ok);
    CHECK_FALSE(ok);
    std::array<uint8_t, 10> short_row{7, 255};
    wire::Reader r(short_row.data(), short_row.size());
    TaskStats out;
    CHECK_FALSE(readTaskStats(r, out));
}

TEST_CASE("The task heap block round-trips at its exact length and refuses truncation (multi_controller/D-123)")
{
    const HeapStats heap{229376, 180224, 0xFFFFFFF0U};
    std::array<uint8_t, kHeapStatsBytes> bytes{};
    wire::Writer w(bytes.data(), bytes.size());
    writeHeapStats(w, heap);
    REQUIRE(w.ok());
    CHECK(w.size() == kHeapStatsBytes);
    CHECK(bytes[0] == 0x00);
    CHECK(bytes[1] == 0x80);
    CHECK(bytes[2] == 0x03);
    wire::Reader r(bytes.data(), bytes.size());
    HeapStats out;
    REQUIRE(readHeapStats(r, out));
    CHECK(r.done());
    CHECK(out == heap);
    wire::Reader truncated(bytes.data(), bytes.size() - 1);
    CHECK_FALSE(readHeapStats(truncated, out));
    CHECK(HeapStats{} == HeapStats{0, 0, 0}); // all zero: unavailable
}
