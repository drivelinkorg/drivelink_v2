#pragma once

// The native backend's worker threads (PeriodicTask, OneShotTimer): how their
// owner ends one.

#include <mutex>
#include <thread>

#include "core_os/detail/timed_wait.hpp"

namespace core_os::native_backend {

/// Set the thread's `flag` (stop or cancel) under `mutex`, wake it through
/// `wake` and join it. Idempotent once the thread is joined.
inline void endThread(std::mutex &mutex, detail::TimedWait &wake, bool &flag, std::thread &thread)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        flag = true;
    }
    wake.notify();
    if (thread.joinable()) {
        thread.join();
    }
}

} // namespace core_os::native_backend
