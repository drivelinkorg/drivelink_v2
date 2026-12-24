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

private:
    std::array<Clock::time_point, 20> m_times{};
    size_t m_count = 0;
    std::atomic<int64_t> m_best_us{INT64_MAX};
};

// Bounded only as a hang guard: with coarse waits it never becomes true.
template <class Done> bool eventually(Done done)
{
    const auto until = Clock::now() + 10s;
    while (!done() && Clock::now() < until) { std::this_thread::sleep_for(5ms); }
    return done();
}
} // namespace

TEST_CASE("native 5 ms waits are not rounded up to the 64 Hz timer")
{
    SUBCASE("PeriodicTask")
    {
        Shortest20 ticks;
        core_os::PeriodicTask task;
        REQUIRE(task.start("t", 4096, 5, core_os::kNoAffinity, 5000,
                           [](void *ctx, uint32_t) { static_cast<Shortest20 *>(ctx)->mark(); }, &ticks) == core_os::kOk);
        CHECK(eventually([&] { return ticks.fine(); }));
        task.stop();
    }
    SUBCASE("PeriodicTimer")
    {
        Shortest20 ticks;
        core_os::PeriodicTimer timer;
        REQUIRE(timer.start("t", 5000, [](void *ctx) { static_cast<Shortest20 *>(ctx)->mark(); }, &ticks) == core_os::kOk);
        CHECK(eventually([&] { return ticks.fine(); }));
        timer.stop();
    }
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
