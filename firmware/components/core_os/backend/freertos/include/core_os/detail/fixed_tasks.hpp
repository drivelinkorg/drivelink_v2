#pragma once

// The fixed tasks' stack and core rows on a FreeRTOS device (multi_controller/D-115): the handles are
// looked up by task name, once cacheHandles() has run after startup, else on
// every read. The ESP-IDF and STM32 backends each give their own table. Each
// backend calls the methods once, so they are always inlined there, as the
// loops they replace were.

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "core_os/detail/fixed_task_rows.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "task_platform.hpp"

namespace core_os::detail {

template <const auto &kNames>
class FixedTasks {
public:
    static_assert(kNames.size() <= drivelink::protocol::kMaxFixedTaskStats);

    /// Look every task up once. Call after all of them exist: a stack read
    /// then never walks the task list (`xTaskGetHandle()`).
    [[gnu::always_inline]] void cacheHandles()
    {
        for (size_t i = 0; i < kNames.size(); ++i) {
            m_handles[i].store(xTaskGetHandle(kNames[i].name), std::memory_order_relaxed);
        }
        m_cached.store(true, std::memory_order_release);
    }

    /// The rows of `core_os::fixedTaskStats()`. The free stack is in bytes
    /// (`StackType_t` is one byte on ESP-IDF and four on STM32).
    [[gnu::always_inline]] size_t stats(std::span<drivelink::protocol::TaskStats> rows) const
    {
        const bool cached = m_cached.load(std::memory_order_acquire);
        return fillFixedTaskRows(
            kNames, rows,
            [&](size_t i) __attribute__((always_inline)) {
                return cached ? m_handles[i].load(std::memory_order_relaxed) : xTaskGetHandle(kNames[i].name);
            },
            [](TaskHandle_t task) __attribute__((always_inline)) {
                return static_cast<uint32_t>(uxTaskGetStackHighWaterMark(task) * sizeof(StackType_t));
            },
            [](TaskHandle_t task) __attribute__((always_inline)) { return rtos_util::task_platform::pinnedCore(task); });
    }

private:
    std::array<std::atomic<TaskHandle_t>, kNames.size()> m_handles{};
    std::atomic<bool> m_cached{false};
};

} // namespace core_os::detail
