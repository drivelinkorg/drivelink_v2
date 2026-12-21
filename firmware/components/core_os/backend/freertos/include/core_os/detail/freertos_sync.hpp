#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace core_os::detail {

/// A FreeRTOS semaphore in its owner's static storage: made with the owner
/// (static storage: it cannot fail), deleted with it.
struct SemaphoreState {
    enum class Kind : uint8_t { Mutex, Binary };

    // Always inlined, so each owner's constructor makes only its own call.
    [[gnu::always_inline]] explicit SemaphoreState(Kind kind)
        : handle(kind == Kind::Mutex ? xSemaphoreCreateMutexStatic(&storage) : xSemaphoreCreateBinaryStatic(&storage))
    {
    }
    ~SemaphoreState() { vSemaphoreDelete(handle); }
    SemaphoreState(const SemaphoreState &) = delete;
    SemaphoreState &operator=(const SemaphoreState &) = delete;

    StaticSemaphore_t storage{};
    SemaphoreHandle_t handle;
};

using MutexState = SemaphoreState;
using EventState = SemaphoreState;

} // namespace core_os::detail
