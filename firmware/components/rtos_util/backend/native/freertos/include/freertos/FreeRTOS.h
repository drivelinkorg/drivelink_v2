#pragma once

// The FreeRTOS names that the shared diagnostics backend uses, for programs that build it natively
// (simulation/D-34). Not a FreeRTOS: only the calls declared in queue.h and task.h exist, over
// rtos_util's native backend.

#include <cstdint>

using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = uint32_t;

inline constexpr BaseType_t pdFALSE = 0;
inline constexpr BaseType_t pdTRUE = 1;
/// As on every target, so a wait rounds as on a board. rtos_util's native Tick is 1 ms.
inline constexpr TickType_t configTICK_RATE_HZ = 100;
