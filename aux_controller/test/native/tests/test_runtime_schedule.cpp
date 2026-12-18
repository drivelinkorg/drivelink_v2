// The link task's pure scheduling part: the snapshot period, the longest
// service time between snapshots and the control wake with its error count.

#include <cstdint>
#include <optional>

#include "doctest.h"

#include "drivelink/aux_runtime/schedule.hpp"

using namespace drivelink::aux_runtime;

TEST_CASE("runtime schedule: a snapshot a second with the longest service since the last")
{
    RunnerSchedule schedule;
    schedule.start(5000);
    uint32_t max = 77;
    CHECK_FALSE(schedule.endService(5000, 5040, max));
    CHECK_FALSE(schedule.endService(6000, 6120, max));
    CHECK_FALSE(schedule.endService(7000, 7010, max));
    CHECK(max == 77); // untouched until a snapshot is due
    CHECK_FALSE(schedule.endService(1004000, 1004999, max));
    CHECK(schedule.endService(1004990, 1005000, max));
    CHECK(max == 999);
    // The next window starts at that snapshot and forgets the old maximum.
    CHECK_FALSE(schedule.endService(1100000, 1100005, max));
    CHECK_FALSE(schedule.endService(2004999, 2004999, max));
    CHECK(schedule.endService(2005000, 2005003, max));
    CHECK(max == 5);
}

TEST_CASE("runtime schedule: the poll period, refused when it has no whole microsecond")
{
    CHECK(pollPeriodUs(1000) == 1000);
    CHECK(pollPeriodUs(1) == 1000000);
    CHECK(pollPeriodUs(1000000) == 1);
    CHECK(pollPeriodUs(0) == 0);
    CHECK(pollPeriodUs(1000001) == 0);
}

TEST_CASE("runtime schedule: the link time is the low 32 bits of the clock")
{
    CHECK(linkTime(0) == 0U);
    CHECK(linkTime(0x1'0000'0005LL) == 5U);
    CHECK(linkTime(0xFFFF'FFFFLL) == 0xFFFFFFFFU);
}

TEST_CASE("runtime schedule: the control wake counts failed programming and retries")
{
    RunnerSchedule schedule;
    uint32_t delay = 0;
    bool succeeds = true;
    const auto program = [&](uint32_t new_delay) {
        delay = new_delay;
        return succeeds;
    };
    schedule.scheduleControl(std::nullopt, 0, program);
    CHECK(schedule.timerErrors() == 0);
    schedule.scheduleControl(100, 40, program);
    CHECK(delay == 60);
    succeeds = false;
    schedule.scheduleControl(300, 100, program);
    CHECK(delay == 200);
    CHECK(schedule.timerErrors() == 1);
    succeeds = true;
    schedule.scheduleControl(300, 110, program);
    CHECK(delay == 190);
    CHECK(schedule.timerErrors() == 1);
    schedule.scheduleControl(std::nullopt, 120, program);
    CHECK(delay == 0); // no deadline: the one-shot stops
    CHECK(schedule.timerErrors() == 1);
}
