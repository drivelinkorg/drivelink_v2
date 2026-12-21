// bus_master::sleepMs() on a FreeRTOS device (ESP-IDF and STM32): a task
// delay rounded up to whole ticks, plus one, because a delay of n ticks can
// end up to one tick early and the wait is a minimum.

#include "bus_master/gpio.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tick_util.hpp"

namespace bus_master {

void sleepMs(uint32_t ms)
{
    if (ms != 0U) {
        vTaskDelay(rtos_util::msToTicksCeil(ms) + 1U);
    }
}

} // namespace bus_master
