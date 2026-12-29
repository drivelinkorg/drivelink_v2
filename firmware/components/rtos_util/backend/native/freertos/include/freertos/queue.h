#pragma once

// A queue on caller-owned storage that can be peeked. No call waits: a timeout other than 0 asserts.

#include <cstddef>
#include <cstdint>
#include <mutex>

#include "freertos/FreeRTOS.h"

/// The queue itself. Give it to xQueueCreateStatic() and use only the handle.
struct StaticQueue_t {
    std::mutex mutex;
    uint8_t *storage = nullptr;
    size_t length = 0;
    size_t item_size = 0;
    size_t read = 0;
    size_t count = 0;
};
using QueueHandle_t = StaticQueue_t *;

/// `storage` holds `length` items of `item_size` bytes. An existing queue in `queue` starts anew, empty.
QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t item_size, uint8_t *storage, StaticQueue_t *queue);
/// pdFALSE: the queue is full.
BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t timeout);
/// The oldest item, which stays in the queue. pdFALSE: the queue is empty.
BaseType_t xQueuePeek(QueueHandle_t queue, void *item, TickType_t timeout);
/// The oldest item, which leaves the queue. pdFALSE: the queue is empty.
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t timeout);
