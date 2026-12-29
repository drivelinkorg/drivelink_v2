#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <cassert>
#include <cstring>

#include "rtos_sync.hpp"

namespace {

static_assert(1000U % configTICK_RATE_HZ == 0U);
constexpr uint32_t kMsPerTick = 1000U / configTICK_RATE_HZ;

rtos_util::Tick nativeTicks(TickType_t ticks)
{
    assert(ticks < rtos_util::kWaitForever / kMsPerTick); // portMAX_DELAY too: a task's waits are bounded
    return rtos_util::ticksForMs(ticks * kMsPerTick);
}

/// Copy the oldest item out. With the queue's mutex held.
bool copyOldest(const StaticQueue_t &queue, void *item)
{
    if (queue.count == 0) { return false; }
    std::memcpy(item, queue.storage + queue.read * queue.item_size, queue.item_size);
    return true;
}

} // namespace

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t item_size, uint8_t *storage, StaticQueue_t *queue)
{
    assert(length != 0 && item_size != 0 && storage != nullptr && queue != nullptr);
    std::lock_guard lock(queue->mutex);
    queue->storage = storage;
    queue->length = length;
    queue->item_size = item_size;
    queue->read = queue->count = 0;
    return queue;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, [[maybe_unused]] TickType_t timeout)
{
    assert(timeout == 0);
    std::lock_guard lock(queue->mutex);
    if (queue->count == queue->length) { return pdFALSE; }
    const size_t index = (queue->read + queue->count) % queue->length;
    std::memcpy(queue->storage + index * queue->item_size, item, queue->item_size);
    ++queue->count;
    return pdTRUE;
}

BaseType_t xQueuePeek(QueueHandle_t queue, void *item, [[maybe_unused]] TickType_t timeout)
{
    assert(timeout == 0);
    std::lock_guard lock(queue->mutex);
    return copyOldest(*queue, item) ? pdTRUE : pdFALSE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, [[maybe_unused]] TickType_t timeout)
{
    assert(timeout == 0);
    std::lock_guard lock(queue->mutex);
    if (!copyOldest(*queue, item)) { return pdFALSE; }
    queue->read = (queue->read + 1) % queue->length;
    --queue->count;
    return pdTRUE;
}

void vTaskDelay(TickType_t ticks) { rtos_util::delayTicks(nativeTicks(ticks)); }

uint32_t ulTaskNotifyTake([[maybe_unused]] BaseType_t clear, TickType_t ticks)
{
    assert(clear == pdTRUE);
    auto *const task = rtos_util::detail::currentTask();
    assert(task != nullptr);
    return rtos_util::detail::takeNotification(*task, nativeTicks(ticks)) ? 1U : 0U;
}
