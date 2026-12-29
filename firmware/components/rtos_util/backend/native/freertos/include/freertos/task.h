#pragma once

#include "freertos/FreeRTOS.h"

void vTaskDelay(TickType_t ticks);

/// Wait for the notification of the StoppableTask that runs the calling thread, which `notify()`,
/// `requestStop()` and `stop()` give. Asserts outside of one. The native task keeps one pending notification
/// and no count, so `clear` has to be pdTRUE. Returns 1, or 0 after `ticks` without one.
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
