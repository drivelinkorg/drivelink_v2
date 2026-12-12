#pragma once
#include <functional>
#include "task.h"

namespace rtos_util {
class StoppableTask {
public:
    int start(const char*, uint32_t, int, std::function<void()> body);
    bool stopRequested() const;
    void waitForNotification(TickType_t) {}
    uint32_t stackHighWaterMark() const { return 3072; }
};
}
