// core_os::PeriodicTask, STM32 backend: a StoppableTask woken by a TaskTimer
// on the timer service, under the watchdog supervisor. The constructor,
// destructor and accessors are shared with ESP-IDF
// (core_os/backend/freertos/src/periodic_task_freertos.cpp).

#include "core_os/periodic_task.hpp"
#include "core_os/detail/periodic_checks.hpp"

#include <algorithm>

#include "stm32_core_os/priorities.hpp"
#include "stm32_core_os/watchdog.hpp"

namespace core_os {
namespace {

uint64_t deadlineFor(uint32_t period)
{
    return std::max<uint64_t>(1'000'000, 4ull * period);
}

}  // namespace

Err PeriodicTask::start(const char* name, uint32_t stack_bytes, uint8_t priority, int8_t core,
                        uint32_t period_us, TickFn fn, void* ctx, bool)
{
    if (detail::checkPeriodicStart(isRunning(), fn, period_us, stm32_core_os::kMinPeriodicUs) !=
            detail::PeriodicRefusal::None ||
        (core != 0 && core != kNoAffinity) || priority == 0 || priority > stm32_core_os::priority::kMaxPeriodic) {
        return -1;
    }
    if (m_state.supervised) {
        m_state.watchdog = stm32_core_os::watch(name, deadlineFor(period_us));
        if (!m_state.watchdog) {
            return -1;
        }
    }
    m_state.requested = core;
    const auto err = m_state.task.start(name, stack_bytes, priority, [this, fn, ctx] {
        while (!m_state.task.stopRequested()) {
            m_state.task.waitForNotification(rtos_util::ticksForMs(100));
            const auto periods = m_state.timer.takeElapsed();
            if (periods && !m_state.task.stopRequested()) {
                fn(ctx, periods);
                if (m_state.watchdog) {
                    stm32_core_os::beat(m_state.watchdog);
                }
            }
        }
    }, core);
    if (err != kOk || m_state.timer.create(m_state.task, name) != kOk ||
        m_state.timer.start(period_us) != kOk) {
        stop();
        return -1;
    }
    m_state.period_us.store(period_us, std::memory_order_relaxed);
    return kOk;
}

Err PeriodicTask::setPeriod(uint32_t period_us)
{
    if (!detail::periodAccepted(period_us, stm32_core_os::kMinPeriodicUs) ||
        (isRunning() && m_state.timer.start(period_us) != kOk)) {
        return -1;
    }
    m_state.period_us.store(period_us, std::memory_order_relaxed);
    if (m_state.watchdog) {
        stm32_core_os::retimeWatchdog(m_state.watchdog, deadlineFor(period_us));
    }
    return kOk;
}

void PeriodicTask::stop()
{
    m_state.timer.destroy();
    m_state.task.requestStop();
    m_state.task.stop();
    if (m_state.watchdog) {
        stm32_core_os::unwatch(m_state.watchdog);
    }
    m_state.watchdog = {};
}

void PeriodicTask::setSupervised(bool supervised) { m_state.supervised = supervised; }


drivelink::protocol::TaskPlacement PeriodicTask::placement() const
{
    drivelink::protocol::TaskPlacement out;
    if (isRunning()) {
        out.requested = m_state.requested;
        out.initial = 0;
        out.effective = 0;
        out.initial_cpu = 0;
        out.cpu = 0;
    }
    return out;
}

}  // namespace core_os
