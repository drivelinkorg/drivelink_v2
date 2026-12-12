#pragma once

#include <atomic>

#include "FreeRTOS.h"
#include "task.h"

#include "core_os/types.hpp"
#include "stm32_core_os/timer_queue.hpp"

namespace stm32_core_os {

bool startTimerService();
uint8_t reserveTaskTimer(TaskHandle_t task, std::atomic<uint32_t>& due);
uint8_t reserveCallbackTimer(core_os::OneShotFn fn, void* ctx);
bool armTimer(uint8_t slot, uint32_t delay, uint32_t period);
bool timerActive(uint8_t slot);
void stopTimer(uint8_t slot);
void releaseTimer(uint8_t slot);
uint32_t takeTaskTimerElapsed(uint8_t slot);
uint64_t currentTimerDeadlineUs();
uint32_t alarmLatencyUs();
uint32_t timerServiceProgress();

// TIM5 IRQ dispatches hardware deadlines. These functions are serialized
// with TIM5 by the service and clock.
void timerInterrupt(uint64_t now, BaseType_t& woken);

}  // namespace stm32_core_os
