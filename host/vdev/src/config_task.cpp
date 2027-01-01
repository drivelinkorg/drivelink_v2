#include "config_task.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <thread>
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

// A pass takes its command first, so one that has run this long takes none any more.
constexpr std::chrono::milliseconds kPassTakesCommand{50};

// Both are far above what a write or a SAVE takes, and the second is below the host's deadline of 1.5 s.
constexpr std::chrono::milliseconds kSlowWrite{100};
constexpr std::chrono::milliseconds kLateSave{1000};

// Whether this thread is in Core::save(), and who traces that.
thread_local bool t_in_save = false;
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

// The linker sends the command service's call of core::Core::save() to wrappedSave() (--wrap in CMakeLists.txt).
core::Status realSave(core::Core &core) __asm__("__real__ZN4core4Core4saveEv");
core::Status wrappedSave(core::Core &core) __asm__("__wrap__ZN4core4Core4saveEv");
core::Status wrappedSave(core::Core &core)
{
    auto *tracer = s_save_tracer.load();
    return tracer != nullptr ? tracer->save(core) : realSave(core);
}

ConfigTask::ConfigTask(Job on_reboot, std::function<uint64_t()> saves_answered, bool trace)
    : m_on_reboot(std::move(on_reboot)), m_saves_answered(std::move(saves_answered)), m_trace(trace),
      m_file_observer{[](void *ctx, const std::filesystem::path &) { static_cast<ConfigTask *>(ctx)->writeBegins(); },
                      [](void *ctx, const std::filesystem::path &path, core_os::Err result, std::chrono::microseconds took)
                      { static_cast<ConfigTask *>(ctx)->writeEnded(path, result, took); },
                      this}
{
    core_os::native::setFileWriteObserver(&m_file_observer);
    if (m_trace) { s_save_tracer = this; }
    core_os::native::setRebootHandler([](void *) { throw Rebooted{}; }, nullptr);
    core_os::native::wrapPeriodicTask(
        "core_cfg",
        [](void *ctx, core_os::TickFn body, void *body_ctx, uint32_t elapsed)
        { static_cast<ConfigTask *>(ctx)->run(body, body_ctx, elapsed); },
        this);
}

ConfigTask::~ConfigTask()
{
    s_save_tracer = nullptr;
    core_os::native::setFileWriteObserver(nullptr);
    core_os::native::wrapPeriodicTask(nullptr, nullptr, nullptr);
    core_os::native::setRebootHandler(nullptr, nullptr);
}

void ConfigTask::begin(core::Core &core)
{
    std::lock_guard lock(m_mutex);
    m_core = &core;
    m_ended = false;
    m_waiting.clear();
    m_last_save.watched = false;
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
        if (m_trace && saves != 0)
        {
            m_last_save = {true, Clock::now(), core_os::nowUs(), m_saves_answered(), 0};
        }
    }
    m_changed.notify_all();
}

void ConfigTask::forgetWaiting()
{
    {
        std::lock_guard lock(m_mutex);
        m_waiting.clear();
        m_last_save.watched = false;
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
    ++m_last_save.passes;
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
    t_in_save = true;
    const auto status = realSave(core);
    t_in_save = false;
    report("SAVE left", " save_us=" + std::to_string(microseconds(Clock::now() - entered)) +
                            " result=" + std::to_string(static_cast<unsigned>(status.result)) +
                            " detail=" + std::to_string(static_cast<unsigned>(status.detail)));
    return status;
}

// From the thread that writes: the command task, or the one that stores the crash counter.
void ConfigTask::writeBegins()
{
    if (t_in_save) { m_write_since = Clock::now().time_since_epoch().count(); }
    if (const auto ms = m_slow_write_ms.load(); ms != 0) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
}

void ConfigTask::writeEnded(const std::filesystem::path &path, core_os::Err result, std::chrono::microseconds took)
{
    if (t_in_save) { m_write_since = 0; }
    if (!m_trace || took < kSlowWrite) { return; }
    std::ostringstream out;
    out << "vdev file write slow t_us=" << core_os::nowUs() << " write_us=" << took.count() << " result=" << result
        << " file=" << path.filename().string() << '\n';
    std::cerr << out.str();
}

// A test that gives up kills vdev, so this tells before that how far the SAVE is.
void ConfigTask::watch()
{
    LastSave save;
    {
        std::lock_guard lock(m_mutex);
        if (!m_last_save.watched || Clock::now() - m_last_save.arrived < kLateSave) { return; }
        m_last_save.watched = false;
        save = m_last_save;
    }
    if (m_saves_answered() != save.answered_before) { return; }
    const auto now = Clock::now();
    const Clock::duration since{m_write_since.load()};
    const auto write_us = since.count() == 0 ? 0 : microseconds(now.time_since_epoch() - since);
    std::ostringstream out;
    const auto device_us = core_os::nowUs();
    out << "vdev SAVE late t_us=" << device_us << " wait_us=" << microseconds(now - save.arrived)
        << " device_us=" << device_us - save.device_us << " passes=" << save.passes << " write_us=" << write_us << '\n';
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
