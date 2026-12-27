#pragma once

/// The ESP-IDF implementations of the runtime's task-context adapters
/// ([adapters.hpp](../../../../include/drivelink/aux_runtime/adapters.hpp)).

#include "drivelink/aux_runtime/adapters.hpp"
#include "task_timer.hpp"

namespace drivelink::aux_runtime::idf {

/// An esp_timer that only notifies the task (`rtos_util::TaskTimer`).
class IdfWakeTimer final : public WakeTimer {
public:
    [[nodiscard]] core_os::Err create(rtos_util::StoppableTask &task, const char *name) override;
    [[nodiscard]] core_os::Err startPeriodic(uint32_t period_us) override;
    [[nodiscard]] core_os::Err startOnce(uint32_t delay_us) override;
    [[nodiscard]] core_os::Err stop() override;
    void destroy() override;

private:
    rtos_util::TaskTimer m_timer;
};

/// The IDF task watchdog (`esp_task_wdt`), for the calling task. The aux's
/// sdkconfig sets its 1 s timeout and the panic on a trip.
class IdfTaskWatchdog final : public TaskWatchdog {
public:
    bool add() override;
    void feed() override;
    void remove() override;
};

/// stdout: UART0 at 115200 on the S3 devkit.
class StdoutLineSink final : public LineSink {
public:
    void writeLine(std::string_view line) override;
};

/// ESP_LOGE / ESP_LOGW with `tag` and esp_err_to_name().
class IdfRunnerLog final : public RunnerLog {
public:
    explicit IdfRunnerLog(const char *tag) : m_tag(tag) {}
    void error(const char *what, core_os::Err err) override;
    void warning(const char *what) override;

private:
    const char *m_tag;
};

} // namespace drivelink::aux_runtime::idf
