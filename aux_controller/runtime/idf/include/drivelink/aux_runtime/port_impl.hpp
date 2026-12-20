#pragma once

/// The ESP-IDF port of the runtime (see ../../../../include/drivelink/aux_runtime/port.hpp):
/// interrupt code in IRAM, a portMUX spinlock per critical section (the S3
/// runs FreeRTOS SMP: an interrupt on one core and a task on the other share
/// it), and the FreeRTOS yield from an interrupt.

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"

#define DRIVELINK_AUX_ISR IRAM_ATTR

namespace drivelink::aux_runtime {

class CriticalSection {
public:
    void enter() { portENTER_CRITICAL(&m_lock); }
    void exit() { portEXIT_CRITICAL(&m_lock); }
    inline __attribute__((always_inline)) void enterFromIsr() { portENTER_CRITICAL_ISR(&m_lock); }
    inline __attribute__((always_inline)) void exitFromIsr() { portEXIT_CRITICAL_ISR(&m_lock); }

private:
    portMUX_TYPE m_lock = portMUX_INITIALIZER_UNLOCKED;
};

inline __attribute__((always_inline)) void yieldFromIsr(BaseType_t woken)
{
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

} // namespace drivelink::aux_runtime
