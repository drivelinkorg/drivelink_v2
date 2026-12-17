// The I2C master's wait on FreeRTOS: a task notification on its own index,
// because index 0 carries the periodic task's wake-ups (timer_service.cpp).
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "stm32_i2c/master.hpp"
#include "tick_util.hpp"

namespace stm32_i2c::os {
namespace {

constexpr UBaseType_t kNotifyIndex = 1;
static_assert(configTASK_NOTIFICATION_ARRAY_ENTRIES > kNotifyIndex,
              "the I2C master waits on its own task-notification index");

} // namespace

void *currentTask() noexcept { return xTaskGetCurrentTaskHandle(); }

void clearNotify() noexcept
{
    (void)xTaskNotifyStateClearIndexed(nullptr, kNotifyIndex);
    (void)ulTaskNotifyValueClearIndexed(nullptr, kNotifyIndex, UINT32_MAX);
}

bool waitNotify(uint32_t timeout_ms) noexcept
{
    // Rounded up to whole ticks, plus one: a wait may end up to a tick early.
    const TickType_t ticks = rtos_util::msToTicksCeil(timeout_ms) + 1U;
    return ulTaskNotifyTakeIndexed(kNotifyIndex, pdTRUE, ticks) != 0U;
}

void notifyFromIsr(void *task) noexcept
{
    if (task == nullptr) { return; }
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveIndexedFromISR(static_cast<TaskHandle_t>(task), kNotifyIndex, &woken);
    portYIELD_FROM_ISR(woken);
}

} // namespace stm32_i2c::os
