#pragma once

/// The STM32 port of the runtime (see ../../../../include/drivelink/aux_runtime/port.hpp):
/// flash code may run in interrupts (no attribute), FreeRTOS's critical
/// section (BASEPRI at configMAX_SYSCALL_INTERRUPT_PRIORITY on a single
/// core, so every object shares it; interrupts above that priority must not
/// use it), and the FreeRTOS yield from an interrupt.

#include "FreeRTOS.h"
#include "task.h"

#define DRIVELINK_AUX_ISR

namespace drivelink::aux_runtime {

class CriticalSection {
public:
    void enter() { taskENTER_CRITICAL(); }
    void exit() { taskEXIT_CRITICAL(); }
    /// Keeps the interrupt mask it replaced for exitFromIsr(). One interrupt
    /// holds a given object at a time: a nested interrupt that could take it
    /// is masked while it is held.
    inline __attribute__((always_inline)) void enterFromIsr() { m_saved_mask = taskENTER_CRITICAL_FROM_ISR(); }
    inline __attribute__((always_inline)) void exitFromIsr() { taskEXIT_CRITICAL_FROM_ISR(m_saved_mask); }

private:
    UBaseType_t m_saved_mask = 0;
};

inline __attribute__((always_inline)) void yieldFromIsr(BaseType_t woken)
{
    portYIELD_FROM_ISR(woken);
}

} // namespace drivelink::aux_runtime
