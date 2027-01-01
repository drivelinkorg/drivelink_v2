#include "rtos_native/device_clock.hpp"

#include <atomic>
#include <thread>

namespace rtos_util::native {

/// The one rule of the process with its lock, and the threads that wait for a held deadline.
struct DeviceClock {
    std::mutex mutex;
    ClockRule rule;
    DeadlineWatch *watches = nullptr;

    static DeviceClock &get()
    {
        static DeviceClock clock;
        return clock;
    }
    static int64_t pcUs()
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    }

    /// Runs `change`, which may move a limit, and wakes who waited for the time that comes free.
    template <class Change> auto run(Change change)
    {
        const int64_t pc_us = pcUs();
        std::lock_guard lock(mutex);
        const auto result = change(rule, pc_us);
        if (watches != nullptr) {
            const int64_t now = rule.now(pc_us);
            for (DeadlineWatch *w = watches; w != nullptr; w = w->m_following) {
                if (w->m_deadline_us <= now) { w->m_wake(w->m_ctx); }
            }
        }
        return result;
    }

    void enter(DeadlineWatch &watch)
    {
        const int64_t pc_us = pcUs();
        std::lock_guard lock(mutex);
        watch.m_wait_us = rule.waitUs(pc_us, watch.m_deadline_us, watch.m_listed);
        if (watch.m_listed) {
            watch.m_following = watches;
            watches = &watch;
        }
    }
    void leave(DeadlineWatch &watch)
    {
        std::lock_guard lock(mutex);
        DeadlineWatch **link = &watches;
        while (*link != &watch) { link = &(*link)->m_following; }
        *link = watch.m_following;
    }
};

namespace {
std::atomic<bool> s_waits{false};
thread_local ClockHolder *t_body = nullptr; ///< the holder whose body this thread runs
} // namespace

void setClockWaits(bool waits) { s_waits.store(waits); }
bool clockWaits() { return s_waits.load(); }

int64_t deviceUs()
{
    auto &clock = DeviceClock::get();
    if (t_body != nullptr) {
        return clock.run([](ClockRule &rule, int64_t pc_us) { return rule.now(pc_us, t_body); }); // may release it
    }
    const int64_t pc_us = DeviceClock::pcUs();
    std::lock_guard lock(clock.mutex);
    return clock.rule.now(pc_us);
}

void beginSteady()
{
    (void)DeviceClock::get().run([](ClockRule &rule, int64_t pc_us) { rule.beginSteady(pc_us); return 0; });
}

void endSteady()
{
    (void)DeviceClock::get().run([](ClockRule &rule, int64_t) { rule.endSteady(); return 0; }); // wakes who waited
}

void startHolder(ClockHolder &holder, uint32_t period_us, bool holds)
{
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) {
        rule.start(holder, pc_us, period_us, holds && clockWaits());
        return 0;
    });
}

void stopHolder(ClockHolder &holder)
{
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) { rule.stop(holder, pc_us); return 0; });
}

void restartHolder(ClockHolder &holder, uint32_t period_us)
{
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) { rule.restart(holder, pc_us, period_us); return 0; });
}

uint32_t beginBody(ClockHolder &holder)
{
    const uint32_t elapsed =
        DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) { return rule.begin(holder, pc_us); });
    if (elapsed != 0U) { t_body = &holder; }
    return elapsed;
}

void endBody(ClockHolder &holder)
{
    t_body = nullptr;
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) { rule.end(holder, pc_us); return 0; });
}

WaitInBody::WaitInBody(int64_t deadline_us) : m_holder(t_body)
{
    if (m_holder == nullptr) { return; }
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) {
        rule.beginWait(*m_holder, pc_us, deadline_us);
        return 0;
    });
}

WaitInBody::~WaitInBody()
{
    if (m_holder == nullptr) { return; }
    (void)DeviceClock::get().run([&](ClockRule &rule, int64_t pc_us) { rule.endWait(*m_holder, pc_us); return 0; });
}

DeadlineWatch::DeadlineWatch(int64_t deadline_us, Wake wake, void *ctx)
    : m_deadline_us(deadline_us), m_wake(wake), m_ctx(ctx)
{
    DeviceClock::get().enter(*this);
}

DeadlineWatch::~DeadlineWatch()
{
    if (m_listed) { DeviceClock::get().leave(*this); }
}

void sleepFor(int64_t us)
{
    const int64_t deadline = deviceUs() + us;
    const WaitInBody in_body(deadline);
    while (true) {
        const DeadlineWatch watch(deadline, [](void *) {}, nullptr);
        if (watch.pcTime().count() == 0) { return; }
        std::this_thread::sleep_for(watch.pcTime());
    }
}

} // namespace rtos_util::native
