#include "core_os/detail/timed_wait.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <ratio>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace core_os::detail {

#ifdef _WIN32

void preemptOthers()
{
    if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL)) {
        std::abort();
    }
}

TimedWait::TimedWait()
    : m_event(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
      m_timer(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS))
{
    if (m_event == nullptr || m_timer == nullptr) {
        std::abort(); // out of handles, or a Windows older than 10 1803
    }
}

TimedWait::~TimedWait()
{
    CloseHandle(m_timer);
    CloseHandle(m_event);
}

void TimedWait::notify() { SetEvent(m_event); }

void TimedWait::waitOnce(std::unique_lock<std::mutex> &lock, std::chrono::steady_clock::time_point deadline)
{
    using Ticks = std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>; // SetWaitableTimer's 100 ns
    const auto left = std::chrono::ceil<Ticks>(deadline - std::chrono::steady_clock::now());
    LARGE_INTEGER due;
    due.QuadPart = -std::max<LONGLONG>(1, left.count()); // negative: relative to now
    if (!SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE)) {
        std::abort();
    }
    lock.unlock();
    const HANDLE handles[] = {m_event, m_timer};
    (void)WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    lock.lock();
}

#else

void preemptOthers() {}
TimedWait::TimedWait() = default;
TimedWait::~TimedWait() = default;
void TimedWait::notify() { m_cv.notify_one(); }
void TimedWait::waitOnce(std::unique_lock<std::mutex> &lock, std::chrono::steady_clock::time_point deadline)
{
    (void)m_cv.wait_until(lock, deadline);
}

#endif

} // namespace core_os::detail
