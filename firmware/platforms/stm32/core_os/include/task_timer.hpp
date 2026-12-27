#pragma once

#include <atomic>

#include "core_os/types.hpp"
#include "stm32_core_os/timer_queue.hpp"
#include "stoppable_task.hpp"

namespace rtos_util {

class TaskTimer {
public:
    TaskTimer() = default;
    ~TaskTimer() { destroy(); }
    TaskTimer(const TaskTimer&) = delete;
    TaskTimer& operator=(const TaskTimer&) = delete;

    [[nodiscard]] core_os::Err create(StoppableTask& task, const char* name);
    [[nodiscard]] core_os::Err start(uint32_t period_us);
    [[nodiscard]] core_os::Err startOnce(uint32_t delay_us);
    [[nodiscard]] core_os::Err setPeriod(uint32_t period_us);
    [[nodiscard]] core_os::Err stop();
    void destroy();
    bool isCreated() const { return m_slot != stm32_core_os::kNoTimer; }
    bool isRunning() const;
    uint32_t periodUs() const { return m_period; }
    uint32_t takeElapsed();

private:
    std::atomic<uint8_t> m_slot{stm32_core_os::kNoTimer};
    uint32_t m_period = 0;
    std::atomic<uint32_t> m_due{0};
};

}  // namespace rtos_util
