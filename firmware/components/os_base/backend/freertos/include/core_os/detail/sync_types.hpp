#pragma once

// The state of core_os::Mutex and core_os::Event on a FreeRTOS device. The
// native backend has its own copy of this header; only os_base's API headers
// include it.

#include "core_os/detail/freertos_sync.hpp"

namespace core_os::detail {

using MutexState = SemaphoreState;
using EventState = SemaphoreState;

} // namespace core_os::detail
