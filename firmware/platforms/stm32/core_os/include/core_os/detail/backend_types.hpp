#pragma once

#include <atomic>

#include "core_os/detail/freertos_sync.hpp"
#include "core_os/types.hpp"
#include "stoppable_task.hpp"
#include "task_timer.hpp"
#include "stm32_core_os/watchdog_supervisor.hpp"

namespace core_os::detail {

struct KvStoreState {};

struct PeriodicTaskState {
    rtos_util::StoppableTask task;
    rtos_util::TaskTimer timer;
    std::atomic<uint32_t> period_us{0};
    stm32_core_os::Participant watchdog{};
    int8_t requested = kNoAffinity;
    bool supervised = true;
};

struct PeriodicTimerState { stm32_core_os::CallbackTimerId id; };
struct OneShotState { stm32_core_os::CallbackTimerId id; };

}  // namespace core_os::detail
