#pragma once

#include <cstdint>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace rtos_util::task_platform {

int32_t alreadyRunning();
int32_t invalidArgument();
int32_t create(TaskFunction_t entry, const char* name, uint32_t stack_bytes, void* arg,
               UBaseType_t priority, TaskHandle_t* handle, BaseType_t core_id);
uint32_t stackFreeBytes(TaskHandle_t handle);
/// The core the task is pinned to now, -1 when it may run on any.
int8_t pinnedCore(TaskHandle_t handle);

} // namespace rtos_util::task_platform
