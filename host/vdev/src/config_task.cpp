#include "config_task.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <type_traits>
#include <utility>
#include <vector>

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

// A pass takes its command first, so one that has run this long takes none any more.
constexpr std::chrono::milliseconds kPassTakesCommand{50};

// Far above what a SAVE takes, and below the host's deadline of 1.5 s.
constexpr std::chrono::milliseconds kLateSave{1000};
constexpr std::chrono::milliseconds kWatchPeriod{20};

// Who traces Core::save().
std::atomic<ConfigTask *> s_save_tracer{nullptr};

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

// The names below hold the function's name and parameters, not what it returns.
static_assert(std::is_same_v<decltype(&core::Core::save), core::Status (core::Core::*)()>);
// The linker sends the command service's call of core::Core::save() to wrappedSave() (--wrap in CMakeLists.txt).
core::Status realSave(core::Core &core) __asm__("__real__ZN4core4Core4saveEv");
core::Status wrappedSave(core::Core &core) __asm__("__wrap__ZN4core4Core4saveEv");
core::Status wrappedSave(core::Core &core)
{
    auto *tracer = s_save_tracer.load();
    return tracer != nullptr ? tracer->save(core) : realSave(core);
}

ConfigTask::ConfigTask(Job on_reboot, std::function<uint64_t()> saves_answered, bool trace)
    : m_on_reboot(std::move(on_reboot)), m_saves_answered(std::move(saves_answered)), m_trace(trace), m_files(trace)
{
    if (m_trace)
    {
        s_save_tracer = this;
        m_watcher = std::thread([this] { watch(); });
    }
    core_os::native::setRebootHandler([](void *) { throw Rebooted{}; }, nullptr);
    core_os::native::wrapPeriodicTask(
        "core_cfg",
        [](void *ctx, core_os::TickFn body, void *body_ctx, uint32_t elapsed)
        { static_cast<ConfigTask *>(ctx)->run(body, body_ctx, elapsed); },
        this);
}

ConfigTask::~ConfigTask()
{
    if (m_watcher.joinable())
    {
        {
            std::lock_guard lock(m_mutex);
            m_watch_ends = true;
        }
        m_watch_wake.notify_all();
        m_watcher.join();
    }
    s_save_tracer = nullptr;
    core_os::native::wrapPeriodicTask(nullptr, nullptr, nullptr);
    core_os::native::setRebootHandler(nullptr, nullptr);
}

void ConfigTask::begin(core::Core &core)
{
    std::lock_guard lock(m_mutex);
    m_core = &core;
    m_ended = false;
    m_waiting.clear();
    m_waiting_saves.clear();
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
        for (unsigned i = 0; m_trace && i < saves; ++i)
        {
            const auto before = m_waiting_saves.empty() ? 0 : m_waiting_saves.back().answer;
            m_waiting_saves.push_back({Clock::now(), core_os::nowUs(), m_passes, std::max(before, m_saves_answered()) + 1});
        }
    }
    m_changed.notify_all();
}

void ConfigTask::forgetWaiting()
{
    {
        std::lock_guard lock(m_mutex);
        m_waiting.clear();
        m_waiting_saves.clear();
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
    ++m_passes;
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
        report("SAVE end", " dispatch_us=" + std::to_string(m_longest_pass_us));
    }
    const auto status = m_core->armStatus();
    if (status == m_traced_arm) { return; }
    const auto previous = std::exchange(m_traced_arm, status);
    if (status == core::ArmStatus::Fault) { report("fault"); }
    else if (previous == core::ArmStatus::Armed) { report("disarm"); }
}

core::Status ConfigTask::save(core::Core &core)
{
    report("SAVE entered");
    const auto entered = Clock::now();
    m_files.saveBegins();
    const auto status = realSave(core);
    m_files.saveEnded();
    report("SAVE left", " save_us=" + std::to_string(microseconds(Clock::now() - entered)) +
                            " result=" + std::to_string(static_cast<unsigned>(status.result)) +
                            " detail=" + std::to_string(static_cast<unsigned>(status.detail)));
    return status;
}

// A test that gives up kills vdev, so this tells before that how far a SAVE is and which file hangs.
void ConfigTask::watch()
{
    std::unique_lock lock(m_mutex);
    while (!m_watch_wake.wait_for(lock, kWatchPeriod, [this] { return m_watch_ends; }))
    {
        lock.unlock();
        m_files.traceRunning();
        traceLateSaves();
        lock.lock();
    }
}

void ConfigTask::traceLateSaves()
{
    const auto now = Clock::now();
    std::vector<WaitingSave> late;
    uint64_t passes = 0;
    {
        std::lock_guard lock(m_mutex);
        const auto answered = m_saves_answered();
        while (!m_waiting_saves.empty())
        {
            const auto &oldest = m_waiting_saves.front();
            const bool waits = oldest.answer > answered;
            if (waits && now - oldest.arrived < kLateSave) { break; }
            if (waits) { late.push_back(oldest); }
            m_waiting_saves.pop_front();
        }
        passes = m_passes;
    }
    if (late.empty()) { return; }
    const auto files = m_files.saveFiles();
    std::ostringstream out;
    for (const auto &save : late)
    {
        const auto device_us = core_os::nowUs();
        out << "vdev SAVE late t_us=" << device_us << " wait_us=" << microseconds(now - save.arrived)
            << " device_us=" << device_us - save.device_us << " passes=" << passes - save.passes
            << " file_us=" << files.running.count() << " files_us=" << files.all.count() << '\n';
    }
    std::cerr << out.str();
}

// One stderr line per event. `max_tick_gap_us` is the longest time since the last line that the command
// task did not run a pass: a request can have waited that long before its dispatch.
void ConfigTask::report(const char *event, const std::string &more)
{
    std::ostringstream out;
    out << "vdev " << event << " t_us=" << core_os::nowUs() << more << " max_tick_gap_us=" << microseconds(std::exchange(m_longest_gap, {}))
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
