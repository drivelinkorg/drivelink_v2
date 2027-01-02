// The device time of the native backends (rtos_util/backend/native): the rule on a simulated PC time,
// then the periodic tasks and waits that follow it, on real threads.
#include "doctest.h"

#include <array>
#include <atomic>
#include <chrono>
#include <thread>

#include "core_os/clock.hpp"
#include "core_os/event.hpp"
#include "core_os/native_clock.hpp"
#include "core_os/native_task.hpp"
#include "core_os/periodic_task.hpp"
#include "core_os/periodic_timer.hpp"
#include "real_clock.hpp"
#include "rtos_native/clock_rule.hpp"
#include "rtos_native/device_clock.hpp"
#include "rtos_sync.hpp"

namespace {
using namespace std::chrono_literals;
using rtos_util::native::ClockHolder;
using rtos_util::native::ClockRule;
constexpr int64_t kCatchUp = ClockRule::kCatchUpUs;

/// One period of `holder` without a pause: its body starts and ends at `pc`.
void tickAt(ClockRule &rule, ClockHolder &holder, int64_t pc)
{
    CHECK(rule.begin(holder, pc) == 1);
    rule.end(holder, pc);
}

/// How many bodies of `holder` run at `pc`, one after the other.
int64_t ticksUntilHeld(ClockRule &rule, ClockHolder &holder, int64_t pc)
{
    int64_t ticks = 0;
    while (rule.begin(holder, pc) == 1U) {
        rule.end(holder, pc);
        ++ticks;
    }
    return ticks;
}
} // namespace

TEST_CASE("device clock: without a holder it is the PC's time")
{
    ClockRule rule;
    CHECK(rule.now(1'000) == 1'000);
    CHECK(rule.now(900'000'000) == 900'000'000);
    bool held = true;
    CHECK(rule.waitUs(900'000'000, 900'000'250, held) == 250);
    CHECK_FALSE(held);
    CHECK(rule.waitUs(900'000'250, 900'000'250, held) == 0);

    // A body that holds nothing counts the periods it missed, and time doesn't wait for it.
    ClockHolder late;
    rule.start(late, 900'001'000, 1'000, false);
    CHECK(rule.now(900'010'500) == 900'010'500);
    CHECK(rule.begin(late, 900'010'500) == 9);
    CHECK(late.nextUs() == 900'011'000);
}

TEST_CASE("device clock: it stops at the earliest deadline until that body starts")
{
    ClockRule rule;
    ClockHolder fast, slow;
    rule.start(fast, 0, 1'000, true);
    rule.start(slow, 0, 2'500, true);
    CHECK(rule.now(999) == 999);
    CHECK(rule.begin(fast, 999) == 0); // not yet
    CHECK(rule.now(1'100) == 1'000);
    bool held = false;
    CHECK(rule.waitUs(1'100, 1'050, held) == ClockRule::kLookAgainUs);
    CHECK(held);

    // The body has started: it sees time pass, but not all of a pause.
    CHECK(rule.begin(fast, 1'100) == 1);
    CHECK(rule.now(1'200) == 1'200);
    CHECK(rule.now(1'700) == 1'250);
    rule.end(fast, 1'700);
    CHECK(rule.now(1'700) == 1'700); // caught up
    CHECK(rule.now(2'600) == 2'000);
    tickAt(rule, fast, 2'600);
    CHECK(rule.now(2'600) == 2'500); // now the slow one holds
    tickAt(rule, slow, 2'600);
    CHECK(rule.now(2'600) == 2'600);
}

TEST_CASE("device clock: a short delay is caught up, the rest of a pause is dropped")
{
    ClockRule rule;
    ClockHolder loop;
    rule.start(loop, 0, 1'000, true);
    SUBCASE("a wake-up that is a little late changes nothing in the long run")
    {
        for (int64_t n = 1; n <= 1'000; ++n) { tickAt(rule, loop, n * 1'000 + 400); }
        CHECK(rule.now(1'000'400) == 1'000'400);
    }
    SUBCASE("up to the limit")
    {
        const int64_t pc = 1'000 + kCatchUp;
        CHECK(ticksUntilHeld(rule, loop, pc) == 1 + kCatchUp / 1'000);
        CHECK(rule.now(pc) == pc);
    }
    SUBCASE("beyond it")
    {
        const int64_t pc = 300'000;
        CHECK(ticksUntilHeld(rule, loop, pc) == 1 + kCatchUp / 1'000);
        CHECK(rule.now(pc) == 1'000 + kCatchUp);
        CHECK(rule.now(pc + 300) == 1'000 + kCatchUp + 300); // and on from there
    }
}

TEST_CASE("device clock: while it is steady, it catches up nothing")
{
    ClockRule rule;
    ClockHolder loop, monitor;
    rule.start(loop, 0, 1'000, true);
    rule.start(monitor, 0, 1'500, true);
    REQUIRE(rule.now(1'700) == 1'000); // held by the loop, 700 us behind
    rule.beginSteady(1'700);
    CHECK(rule.now(1'750) == 1'000);
    tickAt(rule, loop, 1'800); // without it, time would jump to the monitor's 1'500 here
    CHECK(rule.now(1'800) == 1'100);
    CHECK(rule.now(1'700) == 1'100); // a thread that read the PC's clock before

    bool held = false;
    CHECK(rule.waitUs(1'800, 1'500, held) > 0);
    CHECK(held); // so the end wakes who waits
    CHECK(rule.waitUs(1'800, 1'300, held) == 200); // as soon as it can come
    SUBCASE("until it ends")
    {
        rule.endSteady();
        CHECK(rule.now(1'800) == 1'500);
        tickAt(rule, monitor, 1'800);
        CHECK(rule.now(1'800) == 1'800); // nothing of the delay is lost
    }
    SUBCASE("the deadlines still hold it")
    {
        CHECK(rule.now(2'400) == 1'500);
        tickAt(rule, monitor, 2'400);
        CHECK(rule.now(2'400) == 1'700);
        CHECK(rule.now(2'900) == 2'000);
    }
    SUBCASE("a second start counts from there")
    {
        rule.beginSteady(1'900);
        CHECK(rule.now(2'000) == 1'300);
    }
    SUBCASE("or for a while at the most")
    {
        const int64_t end = 1'700 + ClockRule::kSteadyUs;
        const auto tickAll = [&](int64_t pc) { (void)(ticksUntilHeld(rule, loop, pc) + ticksUntilHeld(rule, monitor, pc)); };
        for (int64_t pc = 1'800; pc < end; pc += 100) {
            tickAll(pc);
            REQUIRE(rule.now(pc) == pc - 700);
        }
        tickAll(end);
        CHECK(rule.now(end) == end);
    }
}

TEST_CASE("device clock: no more time goes by than on the PC since the steady start")
{
    ClockRule rule;
    ClockHolder fast, slow;
    rule.start(fast, 0, 1'000, true);
    rule.start(slow, 0, 1'270, true);
    uint32_t jumps = 0; // those that the same readings would have had without it
    for (int64_t pc = 1'000; pc < 400'000; pc += 311) {
        const int64_t late = pc % 7 * 130; // the wake-ups, as a busy PC has them
        const bool steady = pc % 2 == 0;
        if (steady) { rule.beginSteady(pc); }
        const int64_t first = rule.now(pc);
        for (ClockHolder *h : {&fast, &slow}) {
            if (rule.begin(*h, pc + late / 10) != 0U) { rule.end(*h, pc + late / 10); }
        }
        const int64_t span = rule.now(pc + 100) - first;
        if (steady) { REQUIRE(span <= 100); }
        else { jumps += span > 100; }
        rule.endSteady();
    }
    CHECK(jumps > 10);
}

TEST_CASE("device clock: a body that the PC pauses loses no period and doesn't look long")
{
    ClockRule rule;
    ClockHolder loop, monitor;
    rule.start(loop, 0, 1'000, true);
    rule.start(monitor, 0, 10'000, true);
    CHECK(rule.begin(loop, 1'000) == 1);
    CHECK(rule.now(301'000) == 1'250);
    rule.end(loop, 301'000);
    CHECK(rule.now(301'000) == 2'000);
    CHECK(rule.begin(loop, 301'000) == 1);
    CHECK(rule.begin(monitor, 301'000) == 0); // the monitor sees no stall
}

TEST_CASE("device clock: time goes on while a body waits, and the periods count")
{
    ClockRule rule;
    ClockHolder loop;
    rule.start(loop, 0, 1'000, true);
    CHECK(rule.begin(loop, 1'000) == 1);
    rule.beginWait(loop, 1'000, 5'500);
    bool held = true;
    CHECK(rule.waitUs(1'000, 5'500, held) == 4'500);
    CHECK_FALSE(held);
    CHECK(rule.now(5'500) == 5'500);
    CHECK(rule.now(9'000) == 5'500); // not past the end of the wait
    rule.endWait(loop, 9'000);
    CHECK(rule.now(9'000) == 5'750); // the body runs on
    rule.end(loop, 9'000);
    CHECK(rule.begin(loop, 9'000) == 4);
    CHECK(loop.nextUs() == 6'000);
}

TEST_CASE("device clock: a body that waits for the time that it holds is released until it ends")
{
    ClockRule rule;
    ClockHolder loop, monitor;
    rule.start(loop, 0, 1'000, true);
    rule.start(monitor, 0, 10'000, true);
    CHECK(rule.begin(loop, 1'000) == 1);
    const int64_t pc = 3'000;
    for (uint32_t n = 1; n < ClockRule::kSpinReads; ++n) { REQUIRE(rule.now(pc, &loop) == 1'250); }
    SUBCASE("then time follows the PC again, as far as the others let it")
    {
        CHECK(rule.now(pc, &loop) == 3'000);
        CHECK(rule.now(12'000, &loop) == 10'000);
        tickAt(rule, monitor, 12'000);
        CHECK(rule.now(12'000, &loop) == 12'000);
        rule.end(loop, 12'500);
        CHECK(rule.now(15'000) == 12'500); // it holds again, at its missed deadline
        CHECK(rule.begin(loop, 15'000) == 11);
    }
    SUBCASE("reads of a time that moves on don't add up")
    {
        rule.end(loop, pc);
        for (int64_t n = 2; n < 6; ++n) {
            REQUIRE(rule.begin(loop, n * 1'000) == 1);
            for (uint32_t r = 1; r < ClockRule::kSpinReads; ++r) { (void)rule.now(n * 1'000 + 900, &loop); }
            CHECK(rule.now(n * 1'000 + 900) == n * 1'000 + 250);
            rule.end(loop, n * 1'000 + 900);
        }
    }
    SUBCASE("and reads of another thread don't count")
    {
        for (uint32_t n = 0; n < 3U * ClockRule::kSpinReads; ++n) { (void)rule.now(pc); }
        CHECK(rule.now(pc) == 1'250);
    }
}

TEST_CASE("device clock: a body that hangs is released, a halted process isn't taken for one")
{
    ClockRule rule;
    ClockHolder loop, monitor;
    rule.start(loop, 0, 1'000, true);
    rule.start(monitor, 0, 10'000, true);
    CHECK(rule.begin(loop, 1'000) == 1);
    int64_t pc = 2'000;
    bool held = false;
    const auto look = [&](int64_t step) {
        pc += step;
        (void)rule.waitUs(pc, monitor.nextUs(), held);
        return rule.now(pc);
    };
    SUBCASE("after a while of looks")
    {
        pc = 20'000;
        while (pc < ClockRule::kHungUs - 5'000) { REQUIRE(look(1'000) == 1'250); }
        while (pc < ClockRule::kHungUs + 40'000 && look(1'000) == 1'250) {}
        CHECK(rule.now(pc) == 10'000); // the monitor's turn
        CHECK(rule.begin(monitor, pc) == 1);
        rule.end(monitor, pc);
        CHECK(rule.now(pc) > 10'000);
        const int64_t now = rule.now(pc);
        rule.end(loop, pc);
        CHECK(rule.now(pc + 5'000) == now); // it holds again, at its missed deadline
        CHECK(rule.begin(loop, pc + 5'000) > 1);
    }
    SUBCASE("many waiters don't make it sooner")
    {
        pc = 20'000;
        while (pc < ClockRule::kHungUs - 5'000) {
            for (int n = 0; n < 8; ++n) { REQUIRE(look(0) == 1'250); }
            REQUIRE(look(1'000) == 1'250);
        }
    }
    SUBCASE("a pause without looks counts as one")
    {
        for (int64_t n = 0; n < ClockRule::kHungUs / ClockRule::kLookCountsUs - 1; ++n) { REQUIRE(look(10'000'000) == 1'250); }
    }
    SUBCASE("each body counts for itself")
    {
        for (int n = 0; n < 5; ++n) {
            for (int64_t ms = 0; ms < 1'000; ++ms) { (void)look(1'000); }
            CHECK(rule.now(pc) < loop.nextUs());
            rule.end(loop, pc);
            while (rule.begin(monitor, pc) == 1U) { rule.end(monitor, pc); }
            REQUIRE(rule.begin(loop, pc) == 1);
        }
    }
}

TEST_CASE("device clock: a holder that stops or changes its period")
{
    ClockRule rule;
    ClockHolder loop, other;
    rule.start(loop, 0, 1'000, true);
    rule.start(other, 0, 50'000, true);
    CHECK(rule.now(8'000) == 1'000);
    SUBCASE("stop")
    {
        rule.stop(loop, 8'000);
        CHECK(rule.now(8'000) == 8'000);
        rule.stop(loop, 8'000); // idempotent
        rule.stop(other, 9'000);
        CHECK(rule.now(900'000) == 900'000);
    }
    SUBCASE("stop after a pause drops it, as a tick does")
    {
        rule.stop(loop, 500'000);
        CHECK(rule.now(500'000) == 1'000 + kCatchUp);
    }
    SUBCASE("a new period counts from now")
    {
        rule.restart(loop, 8'000, 20'000);
        CHECK(loop.nextUs() == 21'000);
        CHECK(rule.now(8'000) == 8'000);
        CHECK(rule.now(40'000) == 21'000);
    }
}

TEST_CASE("device clock: time never goes backwards")
{
    ClockRule rule;
    ClockHolder loop;
    CHECK(rule.now(5'000) == 5'000);
    CHECK(rule.now(4'000) == 5'000); // a thread that read the PC's clock before another one
    rule.start(loop, 5'000, 1'000, true);
    int64_t last = 0;
    uint32_t steps = 0;
    for (int64_t pc = 5'000; pc < 400'000; pc += 137) {
        if (pc % 11 == 0) { (void)rule.begin(loop, pc); }
        if (pc % 13 == 0) { rule.end(loop, pc); }
        if (pc % 1'009 == 0) { rule.restart(loop, pc, 500 + static_cast<uint32_t>(pc % 3'000)); }
        const int64_t now = rule.now(pc);
        steps += now > last;
        REQUIRE(now >= last);
        last = now;
    }
    CHECK(steps > 10);
}

// -- On real threads -----------------------------------------------------------

namespace {
/// The clock waits for the tasks that start in this scope.
struct ClockWaits {
    ClockWaits() { core_os::native::setClockWaits(true); }
    ~ClockWaits() { core_os::native::setClockWaits(false); }
    ClockWaits(const ClockWaits &) = delete;
    ClockWaits &operator=(const ClockWaits &) = delete;
};

/// A 2 ms task whose body can be kept from ending.
struct Loop {
    std::atomic<bool> pause{false}, paused{false}, spin{false};
    std::atomic<int64_t> spin_us{0};
    std::atomic<uint32_t> ticks{0}, missed{0};
    std::atomic<uint32_t> *watcher = nullptr; ///< a count, and by how much it rose while the body spun
    std::atomic<uint32_t> watched{0};
    std::atomic<bool> spun{false};
    core_os::PeriodicTask task;

    /// Returns once a body is kept from ending, until `pause` is false again.
    void keepBody()
    {
        pause = true;
        REQUIRE(real_clock::waitUntil([&] { return paused.load(); }));
    }

    core_os::Err start()
    {
        return task.start("loop", 4096, 5, core_os::kNoAffinity, 2'000, [](void *ctx, uint32_t elapsed) {
            auto &self = *static_cast<Loop *>(ctx);
            self.missed += elapsed - 1U;
            ++self.ticks;
            while (self.pause) {
                self.paused = true;
                std::this_thread::sleep_for(1ms); // the PC's time: the body doesn't wait for the clock
            }
            if (self.spin.exchange(false)) {
                const auto until = core_os::nowUs() + self.spin_us;
                const uint32_t before = self.watcher != nullptr ? self.watcher->load() : 0U;
                while (core_os::nowUs() < until) {}
                if (self.watcher != nullptr) { self.watched = *self.watcher - before; }
                self.spun = true;
            }
        }, this);
    }
};
} // namespace

TEST_CASE("device clock: the boot clock's offset moves alone")
{
    const auto process = rtos_util::native::deviceUs();
    core_os::native::skipTime(5'000'000);
    CHECK(rtos_util::native::deviceUs() - process < 5'000'000);
    core_os::native::resetBootClock();
    const auto boot = core_os::nowUs();
    CHECK(boot >= 0);
    CHECK(rtos_util::native::deviceUs() - process >= boot);
}

TEST_CASE("device clock: a paused loop stops the time and misses nothing")
{
    const ClockWaits waits;
    Loop loop;
    REQUIRE(loop.start() == core_os::kOk);
    REQUIRE(real_clock::waitUntil([&] { return loop.ticks > 5U; }));
    loop.keepBody();
    const auto before = core_os::nowUs();
    const auto ticks_before = rtos_util::ticksNow();
    std::this_thread::sleep_for(100ms);
    CHECK(core_os::nowUs() - before <= 2'000);
    CHECK(rtos_util::ticksNow() - ticks_before <= 3U);
    loop.pause = false;
    const uint32_t seen = loop.ticks;
    REQUIRE(real_clock::waitUntil([&] { return loop.ticks > seen + 20U; }));
    CHECK(loop.missed == 0);
    loop.task.stop();
}

TEST_CASE("device clock: a steady start keeps the lag of a loop back")
{
    const ClockWaits waits;
    Loop loop;
    REQUIRE(loop.start() == core_os::kOk);
    loop.keepBody();
    std::this_thread::sleep_for(10ms); // the lag
    // Round each PC timestamp as DeviceClock does, so we never check after its steady limit expires.
    const auto pc = std::chrono::time_point_cast<std::chrono::microseconds>(std::chrono::steady_clock::now());
    rtos_util::native::beginSteady();
    const auto device = rtos_util::native::deviceUs();
    loop.pause = false;
    while (true) {
        const auto gone = rtos_util::native::deviceUs() - device;
        const auto pc_now = std::chrono::time_point_cast<std::chrono::microseconds>(std::chrono::steady_clock::now());
        const auto pc_gone = (pc_now - pc).count();
        if (pc_gone >= ClockRule::kSteadyUs) { break; }
        REQUIRE(gone <= pc_gone);
    }
    rtos_util::native::endSteady();
    const uint32_t seen = loop.ticks;
    REQUIRE(real_clock::waitUntil([&] { return loop.ticks > seen + 5U; }));
    CHECK(loop.missed == 0);
    loop.task.stop();
}

TEST_CASE("device clock: a stalled loop doesn't stop the timer that watches it")
{
    const ClockWaits waits;
    Loop loop;
    std::atomic<uint32_t> looks{0};
    core_os::PeriodicTimer monitor;
    REQUIRE(monitor.start("monitor", 5'000, [](void *ctx) { ++*static_cast<std::atomic<uint32_t> *>(ctx); },
                          &looks) == core_os::kOk);
    loop.watcher = &looks;
    REQUIRE(loop.start() == core_os::kOk);
    REQUIRE(real_clock::waitUntil([&] { return loop.ticks > 5U; }));
    loop.spin_us = 100'000;
    loop.spin = true;
    REQUIRE(real_clock::waitUntil([&] { return loop.spun.load(); }));
    CHECK(loop.watched >= 10U); // the monitor looked while the loop stood
    REQUIRE(real_clock::waitUntil([&] { return loop.missed >= 40U; }));
    loop.task.stop();
    monitor.stop();
}

TEST_CASE("device clock: a loop that hangs doesn't stop the time for good")
{
    const ClockWaits waits;
    Loop loop;
    std::atomic<uint32_t> looks{0};
    core_os::PeriodicTimer monitor;
    REQUIRE(monitor.start("monitor", 5'000, [](void *ctx) { ++*static_cast<std::atomic<uint32_t> *>(ctx); },
                          &looks) == core_os::kOk);
    REQUIRE(loop.start() == core_os::kOk);
    loop.keepBody();
    const uint32_t before = looks;
    REQUIRE(real_clock::waitUntil([&] { return looks >= before + 10U; })); // its body still runs
    loop.pause = false;
    REQUIRE(real_clock::waitUntil([&] { return loop.missed > 0U; }));
    loop.task.stop();
    monitor.stop();
}

TEST_CASE("device clock: waits end in device time, and stopping a loop frees them")
{
    const ClockWaits waits;
    Loop loop;
    REQUIRE(loop.start() == core_os::kOk);
    loop.keepBody();
    std::atomic<int> ended{0};
    std::array<std::thread, 3> waiting{
        std::thread([&] { core_os::Event event; CHECK_FALSE(event.wait(20'000)); ++ended; }),
        std::thread([&] { rtos_util::delayTicks(20); ++ended; }),
        std::thread([&] {
            std::array<uint8_t, 4> storage{};
            rtos_util::Queue queue(storage, 1);
            uint8_t item = 0;
            CHECK_FALSE(queue.receive(&item, 20));
            ++ended;
        })};
    std::this_thread::sleep_for(60ms);
    CHECK(ended == 0);
    std::thread stop([&] { loop.task.stop(); }); // joins the body, which is still paused
    loop.pause = false;
    stop.join();
    for (auto &thread : waiting) { thread.join(); }
    CHECK(ended == 3);
}

TEST_CASE("device clock: a wrapped task holds nothing")
{
    const ClockWaits waits;
    core_os::native::wrapPeriodicTask("loop", [](void *, core_os::TickFn body, void *ctx, uint32_t elapsed) {
        body(ctx, elapsed);
    }, nullptr);
    Loop loop;
    REQUIRE(loop.start() == core_os::kOk);
    core_os::native::wrapPeriodicTask(nullptr, nullptr, nullptr);
    loop.keepBody();
    const auto before = core_os::nowUs();
    std::this_thread::sleep_for(20ms);
    CHECK(core_os::nowUs() - before >= 20'000);
    loop.pause = false;
    loop.task.stop();
}
