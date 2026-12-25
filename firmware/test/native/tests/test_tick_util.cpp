// rtos_util::msToTicksCeil() at the firmware's 100 Hz tick
// (static_analysis/D-34).

#include "doctest.h"

#include <cstdint>
#include <initializer_list>

#include "tick_util.hpp"

namespace {

/// FreeRTOS's own conversion, which rounds down.
constexpr TickType_t roundedDown(uint32_t ms)
{
    return static_cast<TickType_t>(static_cast<uint64_t>(ms) * configTICK_RATE_HZ / 1000U);
}

} // namespace

TEST_CASE("tick_util: the firmware's fixed delays are whole ticks, so rounding up keeps them")
{
    for (const uint32_t ms : {10U, 20U, 30U, 50U, 100U, 250U, 1000U, 2000U, 6000U}) {
        CAPTURE(ms);
        CHECK(rtos_util::msToTicksCeil(ms) == roundedDown(ms));
        CHECK(rtos_util::msToTicksCeil(ms) == ms / 10U);
    }
}

TEST_CASE("tick_util: any other delay rounds up to the next tick")
{
    CHECK(rtos_util::msToTicksCeil(0) == 0);
    CHECK(rtos_util::msToTicksCeil(1) == 1);
    CHECK(rtos_util::msToTicksCeil(9) == 1);
    CHECK(rtos_util::msToTicksCeil(11) == 2);
    CHECK(rtos_util::msToTicksCeil(255) == 26);
}
