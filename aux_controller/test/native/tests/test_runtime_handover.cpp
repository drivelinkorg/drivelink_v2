// The STM32 runtime adapters' pure part: who feeds the IWDG (the link task
// once it is on the watchdog, the console task before and after).

#include "doctest.h"

#include "drivelink/aux_runtime/watchdog_handover.hpp"

using drivelink::aux_runtime::WatchdogHandover;

TEST_CASE("runtime watchdog hand-over: the console feeds until the link task takes over")
{
    WatchdogHandover h;
    // A link that never starts (no transport, a refused board): the console
    // keeps the board alive.
    CHECK(h.fallbackFeeds());
    CHECK_FALSE(h.linkFeeds());
    CHECK_FALSE(h.linkOwns());

    h.linkAdded();
    // Only the link task feeds: if it hangs, the watchdog resets the board.
    CHECK(h.linkFeeds());
    CHECK_FALSE(h.fallbackFeeds());
    CHECK(h.linkOwns());

    h.linkRemoved();
    CHECK(h.fallbackFeeds());
    CHECK_FALSE(h.linkFeeds());

    // Exactly one feeder at every step.
    for (int i = 0; i < 4; ++i) {
        if (i % 2 == 0) {
            h.linkAdded();
        } else {
            h.linkRemoved();
        }
        CHECK(h.linkFeeds() != h.fallbackFeeds());
    }
}
