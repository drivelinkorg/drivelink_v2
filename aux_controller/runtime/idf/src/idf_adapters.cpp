#include "drivelink/aux_runtime/idf_adapters.hpp"

#include <cstdio>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_task_wdt.h"

namespace drivelink::aux_runtime::idf {

core_os::Err IdfWakeTimer::create(rtos_util::StoppableTask &task, const char *name)
{
    return m_timer.create(task, name);
}

core_os::Err IdfWakeTimer::startPeriodic(uint32_t period_us) { return m_timer.start(period_us); }

core_os::Err IdfWakeTimer::startOnce(uint32_t delay_us) { return m_timer.startOnce(delay_us); }

core_os::Err IdfWakeTimer::stop() { return m_timer.stop(); }

void IdfWakeTimer::destroy() { m_timer.destroy(); }

bool IdfTaskWatchdog::add() { return esp_task_wdt_add(nullptr) == ESP_OK; }

void IdfTaskWatchdog::feed() { (void)esp_task_wdt_reset(); }

void IdfTaskWatchdog::remove() { (void)esp_task_wdt_delete(nullptr); }

void StdoutLineSink::writeLine(std::string_view line)
{
    printf("%.*s\n", static_cast<int>(line.size()), line.data());
}

void IdfRunnerLog::error(const char *what, core_os::Err err)
{
    ESP_LOGE(m_tag, "%s: %s", what, esp_err_to_name(static_cast<esp_err_t>(err)));
}

void IdfRunnerLog::warning(const char *what) { ESP_LOGW(m_tag, "%s", what); }

} // namespace drivelink::aux_runtime::idf
