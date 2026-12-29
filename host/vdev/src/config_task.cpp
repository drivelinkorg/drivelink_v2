#include "config_task.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "core/loop.hpp"
#include "core_link_platform_config.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_task.hpp"

namespace vdev
{
namespace
{
/// Thrown by core_os::reboot(), which doesn't return on a board either.
struct Rebooted
{
};

int64_t microseconds(std::chrono::steady_clock::duration time)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(time).count();
}

// A pass takes its command first, so one that has run this long takes none any more. On MinGW it can look
// for one for a whole timer tick (15.6 ms), because a condition variable sleeps there also with a timeout of 0.
constexpr std::chrono::milliseconds kPassTakesCommand{50};

// The native backend runs every periodic task at a priority above all others on Windows. The command
// task isn't a loop: on a board it runs below them, and here a SAVE writes files.
void leaveLoopPriority()
{
#ifdef _WIN32
    thread_local bool done = false;
    if (!std::exchange(done, true)) { (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL); }
#endif
}
} // namespace

ConfigTask::ConfigTask(Job on_reboot, std::function<uint64_t()> saves_answered, bool trace)
    : m_on_reboot(std::move(on_reboot)), m_saves_answered(std::move(saves_answered)), m_trace(trace)
{
    core_os::native::setRebootHandler([](void *) { throw Rebooted{}; }, nullptr);
    core_os::native::wrapPeriodicTask(
        "core_cfg",
        [](void *ctx, core_os::TickFn body, void *body_ctx, uint32_t elapsed)
        { static_cast<ConfigTask *>(ctx)->run(body, body_ctx, elapsed); },
        this);
}

ConfigTask::~ConfigTask()
{
    core_os::native::wrapPeriodicTask(nullptr, nullptr, nullptr);
    core_os::native::setRebootHandler(nullptr, nullptr);
}

void ConfigTask::begin(core::Core &core)
{
    std::lock_guard lock(m_mutex);
    m_core = &core;
    m_ended = false;
    m_waiting.clear();
}

void ConfigTask::end()
{
    {
        std::lock_guard lock(m_mutex);
        m_ended = true;
    }
    m_changed.notify_all();
}

void ConfigTask::finish()
{
    std::deque<Job> jobs;
    {
        std::lock_guard lock(m_mutex);
        jobs.swap(m_jobs);
    }
    for (const auto &job : jobs) { job(); }
    m_core = nullptr;
}

void ConfigTask::setSlow(unsigned ms)
{
    {
        std::lock_guard lock(m_mutex);
        m_slow = std::chrono::milliseconds(ms);
    }
    m_changed.notify_all();
}

void ConfigTask::arrived(unsigned commands, unsigned saves)
{
    {
        std::unique_lock lock(m_mutex);
        if (commands != 0 && m_slow.count() != 0)
        {
            // A pass that was let through before these commands could still take the first of them at once. The
            // wait has an end, because a pass that reboots waits for this thread to write its reply.
            m_arriving = true;
            (void)m_changed.wait_for(lock, kPassTakesCommand, [this] { return !m_in_pass; });
            m_arriving = false;
        }
        // CoreLink's queue refuses what is over its depth, so that waits for nothing.
        const auto room = core::platform::kCommandQueueDepth - std::min(m_waiting.size(), core::platform::kCommandQueueDepth);
        m_waiting.insert(m_waiting.end(), std::min<size_t>(commands, room), Clock::now());
        m_saves += saves;
    }
    m_changed.notify_all();
}

void ConfigTask::forgetWaiting()
{
    {
        std::lock_guard lock(m_mutex);
        m_waiting.clear();
    }
    m_changed.notify_all();
}

void ConfigTask::post(Job job)
{
    {
        std::lock_guard lock(m_mutex);
        m_jobs.push_back(std::move(job));
    }
    m_changed.notify_all();
}

// Whether the next pass runs. A pass takes at most one command off CoreLink's queue, and each one is
// noted here before it gets there, outside a pass: so no command runs before its time.
bool ConfigTask::waitForTurn()
{
    std::unique_lock lock(m_mutex);
    while (!m_ended)
    {
        if (!m_jobs.empty())
        {
            const auto job = std::move(m_jobs.front());
            m_jobs.pop_front();
            lock.unlock();
            job();
            lock.lock();
            continue;
        }
        if (m_arriving)
        {
            m_changed.wait(lock);
            continue;
        }
        if (m_slow.count() == 0) { m_waiting.clear(); }
        if (m_waiting.empty()) { break; }
        const auto due = m_waiting.front() + m_slow;
        if (Clock::now() >= due)
        {
            m_waiting.pop_front();
            break;
        }
        m_changed.wait_until(lock, due);
    }
    m_in_pass = !m_ended;
    return m_in_pass;
}

void ConfigTask::passEnded()
{
    {
        std::lock_guard lock(m_mutex);
        m_in_pass = false;
    }
    m_changed.notify_all();
}

void ConfigTask::run(core_os::TickFn body, void *body_ctx, uint32_t elapsed)
{
    leaveLoopPriority();
    if (!waitForTurn()) { return; }
    if (m_trace) { traceBefore(); }
    const auto started = Clock::now();
    bool rebooted = false;
    try
    {
        body(body_ctx, elapsed);
    }
    catch (const Rebooted &)
    {
        rebooted = true;
    }
    passEnded();
    if (m_trace) { traceAfter(started); }
    if (rebooted)
    {
        end();
        m_on_reboot();
    }
}

void ConfigTask::traceBefore()
{
    const auto now = Clock::now();
    if (m_last_pass != Clock::time_point{}) { m_longest_gap = std::max(m_longest_gap, now - m_last_pass); }
    uint64_t saves = 0;
    {
        std::lock_guard lock(m_mutex);
        saves = m_saves;
    }
    // Before the SAVE runs: a test that times out kills vdev, and a SAVE still running then has no end line.
    if (saves != m_saves_started)
    {
        m_saves_started = saves;
        m_longest_pass_us = 0;
        report("SAVE start");
    }
}

void ConfigTask::traceAfter(Clock::time_point started)
{
    m_last_pass = Clock::now();
    m_longest_pass_us = std::max(m_longest_pass_us, microseconds(m_last_pass - started));
    if (const auto ended = m_saves_answered(); ended != m_saves_ended)
    {
        m_saves_ended = ended;
        report("SAVE end", m_longest_pass_us);
    }
    const auto status = m_core->armStatus();
    if (status == m_traced_arm) { return; }
    const auto previous = std::exchange(m_traced_arm, status);
    if (status == core::ArmStatus::Fault) { report("fault"); }
    else if (previous == core::ArmStatus::Armed) { report("disarm"); }
}

// One stderr line per event. `max_tick_gap_us` is the longest time since the last line that the command
// task did not run a pass: a request can have waited that long before its dispatch.
void ConfigTask::report(const char *event, int64_t dispatch_us)
{
    std::ostringstream out;
    out << "vdev " << event << " t_us=" << core_os::nowUs();
    if (dispatch_us >= 0) { out << " dispatch_us=" << dispatch_us; }
    out << " max_tick_gap_us=" << microseconds(std::exchange(m_longest_gap, {}))
        << " arm_state=" << static_cast<unsigned>(m_core->armStatus())
        << " disarm_reason=" << static_cast<unsigned>(m_core->lastDisarmReason()) << " overruns";
    for (size_t i = 0; i < m_core->loopCapacity(); ++i)
    {
        if (const auto *loop = m_core->loopAt(i)) { out << ' ' << unsigned(loop->id()) << '=' << loop->stats().overruns; }
    }
    out << '\n';
    std::cerr << out.str();
}

} // namespace vdev
