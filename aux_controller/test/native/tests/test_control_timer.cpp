// ControlTimer: the one-shot wake aligned to the earliest closed-loop deadline.

#include <cstdint>
#include <optional>

#include "doctest.h"

#include "drivelink/aux_common/control_timer.hpp"

using namespace drivelink::aux_common;

TEST_CASE("control timer: the one-shot follows the earliest deadline and retries failed programming")
{
    ControlTimer timer;
    uint32_t delay = 0;
    unsigned calls = 0;
    bool succeeds = true;
    const auto program = [&](uint32_t new_delay) {
        ++calls;
        delay = new_delay;
        return succeeds;
    };

    CHECK(timer.update(std::nullopt, 0, program));
    CHECK(calls == 0);
    CHECK(timer.update(10, 0xFFFFFFFCU, program));
    CHECK(delay == 14);
    CHECK(timer.update(10, 0, program));
    CHECK(calls == 1);
    CHECK(timer.update(12, 14, program));
    CHECK(delay == 1);

    succeeds = false;
    CHECK_FALSE(timer.update(100, 14, program));
    CHECK(delay == 86);
    succeeds = true;
    CHECK(timer.update(100, 15, program));
    CHECK(delay == 85);

    succeeds = false;
    CHECK_FALSE(timer.update(std::nullopt, 16, program));
    CHECK(delay == 0);
    succeeds = true;
    CHECK(timer.update(std::nullopt, 17, program));
    CHECK(calls == 6);
    CHECK(timer.update(std::nullopt, 18, program));
    CHECK(calls == 6);
}
