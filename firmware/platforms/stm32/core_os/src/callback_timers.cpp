#include "core_os/one_shot.hpp"
#include "core_os/periodic_timer.hpp"

#include "stm32_core_os/timer_service.hpp"

namespace core_os {

PeriodicTimer::~PeriodicTimer() { stop(); }

Err PeriodicTimer::start(const char*, uint32_t period, OneShotFn fn, void* ctx)
{
    if (period < stm32_core_os::kMinPeriodicUs) {
        return -1;
    }
    return stm32_core_os::startCallbackTimer(m_state.id, period, period, fn, ctx, false) ? kOk : -1;
}

void PeriodicTimer::stop() { stm32_core_os::cancelCallbackTimer(m_state.id); }

OneShotTimer::OneShotTimer() = default;
OneShotTimer::~OneShotTimer() { cancel(); }

Err OneShotTimer::start(const char*, uint32_t delay, OneShotFn fn, void* ctx)
{
    return stm32_core_os::startCallbackTimer(m_state.id, delay, 0, fn, ctx, true) ? kOk : -1;
}

void OneShotTimer::cancel() { stm32_core_os::cancelCallbackTimer(m_state.id); }

}  // namespace core_os
