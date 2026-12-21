#pragma once

// The native backend's worker threads (PeriodicTask, OneShotTimer): how their
// owner ends one.

#include <condition_variable>
#include <mutex>
#include <thread>

namespace core_os::native_backend {

/// Set the thread's `flag` (stop or cancel) under `mutex`, wake it through
/// `cv` and join it. Idempotent once the thread is joined.
inline void endThread(std::mutex &mutex, std::condition_variable &cv, bool &flag, std::thread &thread)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        flag = true;
    }
    cv.notify_one();
    if (thread.joinable()) {
        thread.join();
    }
}

} // namespace core_os::native_backend
