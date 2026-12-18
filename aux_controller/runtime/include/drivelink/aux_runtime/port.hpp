#pragma once

/// The runtime's compile-time platform port, for code that runs in
/// interrupts as well as in tasks. Each platform supplies
/// `drivelink/aux_runtime/port_impl.hpp` on its include path (ESP-IDF:
/// `runtime/idf/include/`; STM32 from Phase 9c) with:
///
/// - `DRIVELINK_AUX_ISR`: the attribute for interrupt code and what it calls
///   (`IRAM_ATTR` on the S3, empty where flash code may run in interrupts).
/// - `class CriticalSection` with `enter()`/`exit()` (task context) and
///   `enterFromIsr()`/`exitFromIsr()` (interrupt context), guarding state an
///   interrupt shares with a task (S3: a `portMUX_TYPE` spinlock, per
///   object; STM32 FreeRTOS: `taskENTER_CRITICAL()`, which takes no
///   argument). Short sections only: no call that blocks or allocates.
/// - `void yieldFromIsr(BaseType_t woken)`: the FreeRTOS yield at the end of
///   an interrupt that woke a task.

#include "drivelink/aux_runtime/port_impl.hpp"

namespace drivelink::aux_runtime {

/// Holds a CriticalSection for its scope (task context).
class CriticalGuard {
public:
    explicit CriticalGuard(CriticalSection &section) : m_section(section) { m_section.enter(); }
    ~CriticalGuard() { m_section.exit(); }
    CriticalGuard(const CriticalGuard &) = delete;
    CriticalGuard &operator=(const CriticalGuard &) = delete;

private:
    CriticalSection &m_section;
};

} // namespace drivelink::aux_runtime
