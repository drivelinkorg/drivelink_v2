#pragma once

// The native backend's device time as a rule without threads: device_clock.hpp
// runs it, and the native tests step it with a PC time of their own.

#include <cstdint>

namespace rtos_util::native {

/// A periodic body that device time waits for (simulation/D-35). Its thread owns it; ClockRule
/// changes it. One that was never added follows the same schedule and holds nothing.
class ClockHolder {
public:
    /// The next deadline, in device time.
    int64_t nextUs() const { return m_next_us; }

private:
    friend class ClockRule;

    int64_t m_next_us = 0;
    int64_t m_body_us = 0; ///< as far as time goes while the body runs
    int64_t m_wait_us = 0; ///< the end of a timed wait inside the body; 0: none
    int64_t m_read_us = 0; ///< the held time that the body read last
    int64_t m_hung_us = 0; ///< how long the body has held the time, as the waiters saw it
    uint32_t m_period_us = 0;
    uint32_t m_reads = 0; ///< how often in a row
    bool m_added = false;
    bool m_in_body = false;
    bool m_released = false; ///< until the body ends
    ClockHolder *m_following = nullptr;
};

/// Device time follows the PC's time and stops at the earliest deadline whose body hasn't started, so a
/// pause of the PC is slower time and no missed period. A body that runs takes kBodyShare of its period at
/// the most, so a pause in its middle is no long tick either. All times are microseconds. `pc_us` is the
/// PC's steady clock; a value older than the last one does no harm. The caller serializes the calls.
class ClockRule {
public:
    /// How far device time catches up after it was held. Wake-ups are always a little late, and a 1 kHz
    /// loop would run slow without it. The rest of a pause is dropped: caught up, it would use up the
    /// command watchdog's time before the host could send anything. It catches up in one jump: Windows
    /// wakes a 1 kHz loop almost 1 ms late, and time that ran a quarter faster kept 60 % of the pace.
    static constexpr int64_t kCatchUpUs = 20'000;
    /// A body that runs lets time go on by this part of its period.
    static constexpr uint32_t kBodyShare = 4;
    /// So many reads in a row of a time that the reading body itself holds: it waits for the clock.
    static constexpr uint32_t kSpinReads = 5'000;
    /// A body that holds the time for so long hangs, and is released as well, so the monitor can see it
    /// (simulation/D-85). It is far longer than a busy PC keeps one thread waiting while the others run.
    static constexpr int64_t kHungUs = 3'000'000;
    /// What one look of a waiter adds to that at the most: a halted process has no looks, so its pause doesn't count.
    static constexpr int64_t kLookCountsUs = 20'000;

    /// `body`: the holder whose body calls, or null. One that waits for the held time in a loop, as an
    /// injected stall does, is released until it ends (simulation/D-80).
    int64_t now(int64_t pc_us, ClockHolder *body = nullptr);

    /// How long to wait, in PC time, until device time can reach `deadline_us`. 0: it has. `held`: a
    /// holder is what it waits for, so the time isn't known and the answer is a time to look again.
    /// These looks also find a body that hangs.
    int64_t waitUs(int64_t pc_us, int64_t deadline_us, bool &held);
    static constexpr int64_t kLookAgainUs = 1'000;

    /// The first deadline is one period from now. `holds`: device time waits for this one.
    void start(ClockHolder &holder, int64_t pc_us, uint32_t period_us, bool holds);
    void stop(ClockHolder &holder, int64_t pc_us);
    /// The next deadline is one (new) period from now.
    void restart(ClockHolder &holder, int64_t pc_us, uint32_t period_us);

    /// The body starts, if its deadline has come. @return the periods since the last one; 0: not yet.
    uint32_t begin(ClockHolder &holder, int64_t pc_us);
    void end(ClockHolder &holder, int64_t pc_us);

    /// The body of `holder` waits until `deadline_us` at the most, and time goes on until then.
    void beginWait(ClockHolder &holder, int64_t pc_us, int64_t deadline_us);
    void endWait(ClockHolder &holder, int64_t pc_us);

    /// Until endSteady(), no more device time goes by since this call than PC time does: the lag from before
    /// waits. Time that a holder stops in between is still caught up in a jump, as far as that. Ends by
    /// itself after kSteadyUs. A second call starts anew, and one endSteady() ends them all.
    void beginSteady(int64_t pc_us);
    void endSteady() { m_steady = false; }
    static constexpr int64_t kSteadyUs = 20'000;

private:
    /// Device time if nobody held it.
    int64_t free(int64_t pc_us) const { return pc_us - m_behind_us; }
    /// As far as beginSteady() lets it go.
    int64_t steadyLimitUs(int64_t pc_us) const;
    static int64_t limitUs(const ClockHolder &holder);
    int64_t limitUs() const; ///< the earliest of all
    /// `holder`'s body runs from `held_us` on.
    static void runFrom(ClockHolder &holder, int64_t held_us);
    /// A look at held time: count it for the bodies that hold it, and release one that hangs.
    void lookAtBodies(int64_t pc_us);
    /// After a limit moved: drop what `held_us` is behind by more than kCatchUpUs.
    void dropLag(int64_t pc_us, int64_t held_us);

    ClockHolder *m_first = nullptr;
    int64_t m_behind_us = 0; ///< the PC's time minus device time
    int64_t m_last_us = INT64_MIN;
    int64_t m_look_us = 0; ///< the PC's time of the last look at held time
    bool m_steady = false;
    int64_t m_steady_pc_us = 0; ///< both times at beginSteady()
    int64_t m_steady_us = 0;
};

} // namespace rtos_util::native
