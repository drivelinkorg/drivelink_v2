#pragma once

/// The link task's scheduling decisions, kept pure so the native tests cover
/// them (the task itself runs only on a target): the closed-loop wake, the
/// snapshot period and the longest service time between snapshots.

#include <cstdint>
#include <optional>

#include "drivelink/aux_common/control_timer.hpp"
#include "drivelink/aux_common/time.hpp"

namespace drivelink::aux_runtime {

/// LinkSlave's time: the low 32 bits of the monotonic µs clock
/// (`core_os::nowUs()`); LinkSlave compares spans across the wrap.
constexpr drivelink::aux_common::TimeUs linkTime(int64_t us)
{
    return static_cast<drivelink::aux_common::TimeUs>(static_cast<uint64_t>(us));
}

/// The poll timer's period for `poll_hz` polls a second, or 0 when the rate
/// has no whole-microsecond period (0, or above 1 MHz): the runner refuses it.
constexpr uint32_t pollPeriodUs(uint32_t poll_hz)
{
    return poll_hz == 0 || poll_hz > 1000000U ? 0 : 1000000U / poll_hz;
}

class RunnerSchedule {
public:
    /// How often the link task copies its counters for the stats task.
    static constexpr int64_t kSnapshotPeriodUs = 1000000;
    /// The longest sleep: the poll timer normally wakes the task far sooner.
    static constexpr uint32_t kMaxSleepMs = 10;

    /// The task starts at `now_us`: the first snapshot is due a period later.
    void start(int64_t now_us)
    {
        m_next_snapshot = now_us + kSnapshotPeriodUs;
        m_max_service_us = 0;
    }

    /// One wake's service ran from `begin_us` to `end_us`. True when a
    /// snapshot is due: `max_service_us` is then the longest service since
    /// the last snapshot (this one included), and the next window starts.
    bool endService(int64_t begin_us, int64_t end_us, uint32_t &max_service_us)
    {
        const auto took = static_cast<uint32_t>(end_us - begin_us);
        if (took > m_max_service_us) {
            m_max_service_us = took;
        }
        if (end_us < m_next_snapshot) {
            return false;
        }
        m_next_snapshot = end_us + kSnapshotPeriodUs;
        max_service_us = m_max_service_us;
        m_max_service_us = 0;
        return true;
    }

    /// Keep the one-shot control wake on `deadline`
    /// (ChannelBank::nextControlDeadline). `program(delay_us)` starts the
    /// one-shot, or stops it for 0, and returns false on a failure, which
    /// counts in timerErrors(); the periodic poll still serves overdue
    /// channels and the next call programs the timer again.
    template<class Program>
    void scheduleControl(std::optional<drivelink::aux_common::TimeUs> deadline, drivelink::aux_common::TimeUs now,
                         Program program)
    {
        if (!m_control.update(deadline, now, program)) {
            ++m_timer_errors;
        }
    }

    uint32_t timerErrors() const { return m_timer_errors; }

private:
    int64_t m_next_snapshot = kSnapshotPeriodUs;
    uint32_t m_max_service_us = 0;
    drivelink::aux_common::ControlTimer m_control;
    uint32_t m_timer_errors = 0;
};

} // namespace drivelink::aux_runtime
