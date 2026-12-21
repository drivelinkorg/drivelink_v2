// core_os::PeriodicTask: what the ESP-IDF and STM32 backends share
// (code_duplication/D-47). Each backend keeps its own start(), setPeriod(),
// stop() and tick loop: the ESP-IDF Task WDT and bench-crash placement, the
// STM32 watchdog supervisor and timer service. Both PeriodicTaskStates hold a
// StoppableTask `task` and the atomic `period_us`.

#include "core_os/periodic_task.hpp"

namespace core_os {

PeriodicTask::PeriodicTask() = default;

PeriodicTask::~PeriodicTask()
{
    stop();
}

bool PeriodicTask::isRunning() const
{
    return m_state.task.isRunning();
}

uint32_t PeriodicTask::periodUs() const
{
    return m_state.period_us.load(std::memory_order_relaxed);
}

uint32_t PeriodicTask::stackHighWaterMark() const
{
    return m_state.task.stackHighWaterMark();
}

} // namespace core_os
