#pragma once

/// The runtime's platform adapters that run in task context: one interface
/// here, one implementation per platform (the ESP-IDF ones in
/// `runtime/idf/`, the STM32 ones from Phase 9c). The two adapters that
/// interrupt code uses, the critical section and the interrupt-code
/// attribute, are compile-time instead ([port.hpp](port.hpp)): an interrupt
/// must not take a virtual call through flash.
///
/// Nothing here allocates per call; every call is bounded.

#include <cstdint>
#include <string_view>

#include "core_os/types.hpp"

namespace rtos_util {
class StoppableTask;
}

namespace drivelink::aux_runtime {

/// The adapters' common shape: not copyable, and never deleted through the
/// interface (the target owns each implementation).
class Adapter {
public:
    Adapter(const Adapter &) = delete;
    Adapter &operator=(const Adapter &) = delete;

protected:
    Adapter() = default;
    ~Adapter() = default;
};

/// A timer whose only job is to wake one task (the link task): periodic for
/// the poll, one-shot for the next closed-loop deadline. S3: an esp_timer
/// (`rtos_util::TaskTimer`); STM32: a hardware timer interrupt.
class WakeTimer : public Adapter {
public:
    /// The stopped timer, waking `task`. `task` and `name` outlive it.
    [[nodiscard]] virtual core_os::Err create(rtos_util::StoppableTask &task, const char *name) = 0;
    /// Wake every `period_us` (> 0), restarting if it runs.
    [[nodiscard]] virtual core_os::Err startPeriodic(uint32_t period_us) = 0;
    /// One wake after `delay_us`, replacing any scheduled wake.
    [[nodiscard]] virtual core_os::Err startOnce(uint32_t delay_us) = 0;
    /// Stop waking. Idempotent.
    [[nodiscard]] virtual core_os::Err stop() = 0;
    /// Stop, wait out an in-flight callback and delete the timer. Idempotent,
    /// also when create() never ran or failed. Call it before the task it
    /// wakes goes away.
    virtual void destroy() = 0;

protected:
    ~WakeTimer() = default;
};

/// The hardware or RTOS watchdog the link task feeds, so a hung link task
/// resets the aux (S3: the task watchdog with a panic; STM32: the IWDG).
/// Called from the link task only.
class TaskWatchdog : public Adapter {
public:
    /// Put the calling task on the watchdog. False if it could not.
    virtual bool add() = 0;
    /// The calling task is alive.
    virtual void feed() = 0;
    /// Take the calling task off the watchdog (the link task stopping).
    virtual void remove() = 0;

protected:
    ~TaskWatchdog() = default;
};

/// Where the stats lines go (S3: stdout on UART0; STM32: the USB CDC
/// console). Called from the stats task only, never from the link task.
class LineSink : public Adapter {
public:
    /// One whole line, without its line end; the sink adds it.
    virtual void writeLine(std::string_view line) = 0;

protected:
    ~LineSink() = default;
};

/// The runner's start-up errors and warnings, in the platform's log (S3:
/// ESP_LOGE / ESP_LOGW with the "aux_link" tag). Never called per exchange.
class RunnerLog : public Adapter {
public:
    /// "<what>: <the platform's name for err>".
    virtual void error(const char *what, core_os::Err err) = 0;
    virtual void warning(const char *what) = 0;

protected:
    ~RunnerLog() = default;
};

} // namespace drivelink::aux_runtime
