#pragma once

// Waiting on the real clock in native tests. A loaded desktop wakes a 1 ms
// sleep 100 ms late or more, so a test waits for what it expects instead of
// for a fixed time, and the bound is only a hang guard
// (firmware/test/CLAUDE.md).

#include <chrono>
#include <thread>

namespace real_clock {

/// How long a wait may take before the test gives up.
inline constexpr std::chrono::milliseconds kHangGuard{10000};

/// Run `step` (a tick, say) about every millisecond until `done`, for at
/// most kHangGuard. Returns whether `done` holds.
template <class Done, class Step> bool waitUntil(Done done, Step step)
{
    const auto until = std::chrono::steady_clock::now() + kHangGuard;
    while (!done() && std::chrono::steady_clock::now() < until) {
        step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done();
}

/// Sleep about every millisecond until `done`, for at most kHangGuard.
template <class Done> bool waitUntil(Done done)
{
    return waitUntil(done, [] {});
}

} // namespace real_clock
