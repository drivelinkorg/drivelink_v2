#pragma once

// The device time of the native backends: what core_os::nowUs(), the ticks, the periodic tasks and
// every timed wait read. It is the PC's steady clock, unless periodic tasks hold it (clock_rule.hpp).
// Any thread may call these, also from a real-time body: they don't allocate.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

#include "rtos_native/clock_rule.hpp"

namespace rtos_util::native {

/// Whether the loops and timers that start from now on hold device time. Off at first, and off in the
/// native tests; vdev turns it on. Change it only while none runs.
void setClockWaits(bool waits);
bool clockWaits();

/// Device time in microseconds, monotonic for the whole process.
int64_t deviceUs();

/// ClockRule's calls of the same names: between them no more device time goes by than PC time since the
/// first, for a while at the most.
/// Any thread may call either.
void beginSteady();
void endSteady();

// -- The threads of periodic tasks and timers ----------------------------------

/// ClockRule's calls of the same names, at the PC's time of the call. startHolder() may run on the
/// owner's thread; the others belong to the thread of the body. `holds` does nothing with setClockWaits() off.
void startHolder(ClockHolder &holder, uint32_t period_us, bool holds);
void stopHolder(ClockHolder &holder);
void restartHolder(ClockHolder &holder, uint32_t period_us);
uint32_t beginBody(ClockHolder &holder);
void endBody(ClockHolder &holder);

// -- Timed waits ---------------------------------------------------------------

/// Around a timed wait: when the body of a holder waits, time goes on until `deadline_us`.
class WaitInBody {
public:
    explicit WaitInBody(int64_t deadline_us);
    ~WaitInBody();
    WaitInBody(const WaitInBody &) = delete;
    WaitInBody &operator=(const WaitInBody &) = delete;

private:
    ClockHolder *m_holder;
};

/// One look at the clock of a thread that waits for `deadline_us`. While it lives and time is held,
/// `wake(ctx)` is called once the deadline has come. `wake` must not take a lock that is held around
/// calls of this header.
class DeadlineWatch {
public:
    using Wake = void (*)(void *ctx);
    DeadlineWatch(int64_t deadline_us, Wake wake, void *ctx);
    ~DeadlineWatch();
    DeadlineWatch(const DeadlineWatch &) = delete;
    DeadlineWatch &operator=(const DeadlineWatch &) = delete;

    /// How long to wait before the next look, in PC time. 0: the deadline has come.
    std::chrono::microseconds pcTime() const { return std::chrono::microseconds(m_wait_us); }

private:
    friend struct DeviceClock;

    const int64_t m_deadline_us;
    const Wake m_wake;
    void *const m_ctx;
    int64_t m_wait_us = 0;
    bool m_listed = false;
    DeadlineWatch *m_following = nullptr;
};

/// Wait on `cv` until `ready()` or for `timeout_us` of device time. @return ready()
template <class Ready>
bool waitFor(std::condition_variable &cv, std::unique_lock<std::mutex> &lock, int64_t timeout_us, Ready ready)
{
    if (ready()) { return true; }
    if (timeout_us <= 0) { return false; } // MinGW sleeps for a timer tick also with a timeout of 0
    const int64_t deadline = deviceUs() + timeout_us;
    const WaitInBody in_body(deadline);
    while (!ready()) {
        const DeadlineWatch watch(deadline, [](void *ctx) { static_cast<std::condition_variable *>(ctx)->notify_all(); }, &cv);
        if (watch.pcTime().count() == 0) { return false; }
        (void)cv.wait_for(lock, watch.pcTime());
    }
    return true;
}

/// Sleep for at least `us` of device time.
void sleepFor(int64_t us);

} // namespace rtos_util::native
