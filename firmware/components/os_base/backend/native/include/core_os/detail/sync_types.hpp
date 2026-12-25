#pragma once

// The state of core_os::Mutex and core_os::Event in the native backend. The
// FreeRTOS backend has its own copy of this header; only os_base's API headers
// include it.

#include <mutex>

#include "core_os/detail/timed_wait.hpp"

namespace core_os::detail {

struct MutexState {
    std::mutex mutex;
};

struct EventState {
    std::mutex mutex;
    TimedWait wake;
    bool set = false;
};

} // namespace core_os::detail
