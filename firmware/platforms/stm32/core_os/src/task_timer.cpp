#include "task_timer.hpp"
#include "stm32_core_os/timer_service.hpp"

namespace rtos_util {

using namespace stm32_core_os;

core_os::Err TaskTimer::create(StoppableTask& task, const char*)
{
    const auto handle = task.m_state.handle.load(std::memory_order_acquire);
    if (isCreated() || handle == nullptr) {
        return -1;
    }
    m_slot = reserveTaskTimer(handle, m_due);
    return isCreated() ? core_os::kOk : -1;
}

core_os::Err TaskTimer::start(uint32_t period_us)
{
    if (!period_us || !armTimer(m_slot, period_us, period_us)) {
        return -1;
    }
    m_period = period_us;
    return core_os::kOk;
}

core_os::Err TaskTimer::startOnce(uint32_t delay_us)
{
    if (!armTimer(m_slot, delay_us, 0)) {
        return -1;
    }
    m_period = 0;
    return core_os::kOk;
}

core_os::Err TaskTimer::setPeriod(uint32_t period_us)
{
    if (!isCreated() || period_us < kMinPeriodicUs) {
        return -1;
    }
    if (isRunning()) {
        return start(period_us);
    }
    m_period = period_us;
    return core_os::kOk;
}

core_os::Err TaskTimer::stop()
{
    stopTimer(m_slot);
    return core_os::kOk;
}

void TaskTimer::destroy()
{
    releaseTimer(m_slot.exchange(kNoTimer, std::memory_order_relaxed));
    m_period = 0;
}

bool TaskTimer::isRunning() const
{
    return timerActive(m_slot);
}

uint32_t TaskTimer::takeElapsed()
{
    return takeTaskTimerElapsed(m_slot);
}

}  // namespace rtos_util
