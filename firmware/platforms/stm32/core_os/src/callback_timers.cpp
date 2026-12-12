#include "core_os/one_shot.hpp"
#include "core_os/periodic_timer.hpp"

#include "stm32_core_os/timer_service.hpp"

namespace core_os {
namespace {

Err startCallback(uint8_t& slot, uint32_t delay, uint32_t period, OneShotFn fn, void* ctx)
{
    if (!fn) {
        return -1;
    }
    slot = stm32_core_os::reserveCallbackTimer(fn, ctx);
    if (!stm32_core_os::armTimer(slot, delay, period)) {
        stm32_core_os::releaseTimer(slot);
        slot = stm32_core_os::kNoTimer;
        return -1;
    }
    return kOk;
}

void cancelCallback(uint8_t& slot)
{
    const auto active = slot;
    slot = stm32_core_os::kNoTimer;
    stm32_core_os::releaseTimer(active);
}

}  // namespace

PeriodicTimer::~PeriodicTimer() { stop(); }

Err PeriodicTimer::start(const char*, uint32_t period, OneShotFn fn, void* ctx)
{
    if (!period || m_state.slot != stm32_core_os::kNoTimer) {
        return -1;
    }
    return startCallback(m_state.slot, period, period, fn, ctx);
}

void PeriodicTimer::stop() { cancelCallback(m_state.slot); }

OneShotTimer::OneShotTimer() = default;
OneShotTimer::~OneShotTimer() { cancel(); }

Err OneShotTimer::start(const char*, uint32_t delay, OneShotFn fn, void* ctx)
{
    cancel();
    return startCallback(m_state.slot, delay, 0, fn, ctx);
}

void OneShotTimer::cancel() { cancelCallback(m_state.slot); }

}  // namespace core_os
