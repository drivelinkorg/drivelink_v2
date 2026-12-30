#pragma once

// The native backend's timed wait: how its worker threads and events wait for
// a deadline or a notification.

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "rtos_native/device_clock.hpp"

namespace core_os::detail {

/// A condition variable for one waiter whose deadlines are kept to about 1 ms.
///
/// On Windows it waits on a high-resolution waitable timer: MinGW's timed
/// condition variable waits end on a 15.6 ms step (64 Hz), whatever
/// timeBeginPeriod() asked for (ci_gate/D-19). Elsewhere it is a
/// std::condition_variable.
class TimedWait {
public:
    TimedWait();
    ~TimedWait();
    TimedWait(const TimedWait &) = delete;
    TimedWait &operator=(const TimedWait &) = delete;

    /// Wake the waiter. Change what it waits for under the mutex first.
    void notify();

    /// Wait until `ready()` or the device time `deadline_us`. `lock` is held around
    /// `ready()` and on return. @return ready()
    template <class Ready>
    bool waitUntil(std::unique_lock<std::mutex> &lock, int64_t deadline_us, Ready ready)
    {
        while (!ready()) {
            const rtos_util::native::DeadlineWatch watch(
                deadline_us, [](void *self) { static_cast<TimedWait *>(self)->notify(); }, this);
            if (watch.pcTime().count() == 0) {
                return false;
            }
            waitOnce(lock, watch.pcTime());
        }
        return true;
    }

private:
    /// Return after a notification, after `at_most` or spuriously.
    void waitOnce(std::unique_lock<std::mutex> &lock, std::chrono::microseconds at_most);

#ifdef _WIN32
    void *m_event = nullptr; ///< auto-reset: a notification before the wait is kept
    void *m_timer = nullptr;
#else
    std::condition_variable m_cv;
#endif
};

/// Run the calling thread before ordinary threads, as a device's loop and
/// timer tasks do. On Windows it gets time-critical priority: on a busy PC the
/// loops otherwise miss most of their ticks (ci_gate/D-21). No effect elsewhere.
void preemptOthers();

} // namespace core_os::detail
