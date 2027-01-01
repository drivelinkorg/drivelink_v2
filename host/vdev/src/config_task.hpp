#pragma once

// What vdev puts around the passes of the device's command task (`core_cfg`): the scenario `slow`,
// work on state that belongs to that task, the reboot and the test trace.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "core/core.hpp"
#include "core_os/types.hpp"
#include "file_trace.hpp"

namespace vdev
{

class ConfigTask
{
public:
    using Job = std::function<void()>;

    /// `on_reboot`: the device reboots; from the command task, which then runs nothing more until
    /// end(). `saves_answered`: how many SAVEs the device has answered, for the trace.
    ConfigTask(Job on_reboot, std::function<uint64_t()> saves_answered, bool trace);
    ~ConfigTask();
    ConfigTask(const ConfigTask &) = delete;
    ConfigTask &operator=(const ConfigTask &) = delete;

    // -- Main thread ---------------------------------------------------------

    /// Before a CoreLink on `core` starts.
    void begin(core::Core &core);
    /// Before that CoreLink is destroyed: no pass starts any more, and a held one is given up.
    void end();
    /// After it: runs the jobs that are left, here. `core` may go afterwards.
    void finish();

    /// Hold every core command back until it is `ms` old. 0 ends that.
    void setSlow(unsigned ms);
    /// `commands` core commands are on their way to the device, `saves` of them a SAVE. Call it before
    /// they get there. With setSlow() it waits for a pass that runs, but not long.
    void arrived(unsigned commands, unsigned saves);
    /// Every file write and erase takes `ms` longer. 0 ends that.
    void setSlowWrites(unsigned ms) { m_files.setSlow(ms); }
    /// The connection ended, so what waits is refused and needs no delay.
    void forgetWaiting();
    /// Run `job` between two passes, also while a pass is held back.
    void post(Job job);

    // -- Command task --------------------------------------------------------

    /// Core::save(), with its trace.
    core::Status save(core::Core &core);

private:
    using Clock = std::chrono::steady_clock;

    void run(core_os::TickFn body, void *body_ctx, uint32_t elapsed);
    bool waitForTurn();
    void passEnded();
    void traceBefore();
    void traceAfter(Clock::time_point started);
    void report(const char *event, const std::string &more = {});
    void watch();
    void traceLateSaves();

    const Job m_on_reboot;
    const std::function<uint64_t()> m_saves_answered;
    const bool m_trace;

    std::mutex m_mutex;
    std::condition_variable m_changed;
    core::Core *m_core = nullptr;
    bool m_ended = true;
    bool m_in_pass = false;
    bool m_arriving = false; ///< arrived() waits for the pass to end, so no other starts
    std::chrono::milliseconds m_slow{0};
    std::deque<Clock::time_point> m_waiting; ///< arrival times, oldest first
    std::deque<Job> m_jobs;
    uint64_t m_saves = 0;
    uint64_t m_passes = 0; ///< that started

    // What the watcher traces. It is a thread of its own, because a disk that hangs can stop the command
    // task and the main thread.
    struct WaitingSave
    {
        Clock::time_point arrived{};
        int64_t device_us = 0; ///< the device's time then
        uint64_t passes = 0;   ///< m_passes then
        uint64_t answer = 0;   ///< savesAnswered() once this one is answered
    };
    std::deque<WaitingSave> m_waiting_saves; ///< oldest first; one that was traced as late is gone
    bool m_watch_ends = false;
    std::condition_variable m_watch_wake;
    FileTrace m_files;
    std::thread m_watcher;

    // The trace, only from the command task.
    core::ArmStatus m_traced_arm = core::ArmStatus::Disarmed;
    uint64_t m_saves_started = 0, m_saves_ended = 0;
    int64_t m_longest_pass_us = 0;
    Clock::time_point m_last_pass{};
    Clock::duration m_longest_gap{};
};

} // namespace vdev
