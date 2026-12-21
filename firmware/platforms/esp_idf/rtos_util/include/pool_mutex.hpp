#pragma once

// The mutex of a HAL's static peripheral pool (MCPWM, LEDC, PCNT).

#include <cassert>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace rtos_util {

/// The mutex that guards `Pool`'s units, made on first use. A function-local
/// static: C++ guarantees one-time, thread-safe initialisation (ESP-IDF
/// implements the guard with FreeRTOS), so two tasks taking their first unit
/// at once can't create two mutexes. Each pool type gets its own mutex.
template <class Pool>
SemaphoreHandle_t poolMutex()
{
    static const SemaphoreHandle_t mutex = [] {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        assert(m != nullptr);
        return m;
    }();
    return mutex;
}

} // namespace rtos_util
