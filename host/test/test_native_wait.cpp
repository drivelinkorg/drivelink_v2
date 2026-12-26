// The native backend's timed waits as vdev's build has them: Qt's MinGW rounds
// a timed condition variable wait up to a 15.6 ms step, which made vdev's
// loops lose ticks and look stalled (ci_gate/D-19).
#include "doctest.h"
#include "core_os/event.hpp"
#include "core_os/periodic_task.hpp"
#include "core_os/periodic_timer.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// The shortest time that 20 waits in a row took. A busy PC lengthens some
// waits, but on 15.6 ms steps no 20 of them can end within 290 ms.
class Shortest20 {
public:
    void mark()
    {
        const auto now = Clock::now();
        const auto n = m_count++;
        if (n >= m_times.size()) {
            m_best_us = std::min<int64_t>(m_best_us, std::chrono::duration_cast<std::chrono::microseconds>(
                                                         now - m_times[n % m_times.size()]).count());
        }
        m_times[n % m_times.size()] = now;
    }
    bool fine() const { return m_best_us < 200000; }
    static void onTick(void *ctx, uint32_t) { static_cast<Shortest20 *>(ctx)->mark(); }
    static void onTimer(void *ctx) { static_cast<Shortest20 *>(ctx)->mark(); }

private:
    std::array<Clock::time_point, 20> m_times{};
    size_t m_count = 0;
    std::atomic<int64_t> m_best_us{INT64_MAX};
};

// Starts it and waits for 20 quick ticks, bounded only as a hang guard: with
// coarse waits they never come.
template <class Periodic, class... Args> void checkTicks(Args... args)
{
    Shortest20 ticks;
    Periodic periodic;
    REQUIRE(periodic.start(args..., &ticks) == core_os::kOk);
    const auto until = Clock::now() + 10s;
    while (!ticks.fine() && Clock::now() < until) { std::this_thread::sleep_for(5ms); }
    CHECK(ticks.fine());
    periodic.stop();
}
} // namespace

TEST_CASE("native 5 ms waits are not rounded up to the 64 Hz timer")
{
    SUBCASE("PeriodicTask")
    {
        checkTicks<core_os::PeriodicTask>("t", 4096, uint8_t{5}, core_os::kNoAffinity, 5000, Shortest20::onTick);
    }
    SUBCASE("PeriodicTimer") { checkTicks<core_os::PeriodicTimer>("t", 5000, Shortest20::onTimer); }
    SUBCASE("Event timeout")
    {
        Shortest20 waits;
        core_os::Event event;
        const auto until = Clock::now() + 10s;
        while (!waits.fine() && Clock::now() < until) {
            CHECK_FALSE(event.wait(5000));
            waits.mark();
        }
        CHECK(waits.fine());
    }
}

#ifdef _WIN32
// Without it, vdev's loops miss most of their ticks on a busy PC (ci_gate/D-21).
TEST_CASE("native loops and timers run before ordinary threads")
{
    std::atomic<int> priority{THREAD_PRIORITY_ERROR_RETURN};
    const auto check = [&](auto &periodic) {
        const auto until = Clock::now() + 10s; // a hang guard
        while (priority == THREAD_PRIORITY_ERROR_RETURN && Clock::now() < until) { std::this_thread::sleep_for(1ms); }
        periodic.stop();
        CHECK(priority == THREAD_PRIORITY_TIME_CRITICAL);
    };
    SUBCASE("PeriodicTask")
    {
        core_os::PeriodicTask task;
        REQUIRE(task.start("t", 4096, 5, core_os::kNoAffinity, 1000, [](void *ctx, uint32_t) {
            *static_cast<std::atomic<int> *>(ctx) = GetThreadPriority(GetCurrentThread());
        }, &priority) == core_os::kOk);
        check(task);
    }
    SUBCASE("PeriodicTimer")
    {
        core_os::PeriodicTimer timer;
        REQUIRE(timer.start("t", 1000, [](void *ctx) {
            *static_cast<std::atomic<int> *>(ctx) = GetThreadPriority(GetCurrentThread());
        }, &priority) == core_os::kOk);
        check(timer);
    }
}
#endif
