#include "drivelink/aux_runtime/stats_task.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tick_util.hpp"

namespace drivelink::aux_runtime {

core_os::Err StatsTask::start()
{
    return m_task.start("aux_stats", m_config.stack_bytes, m_config.priority, [this] { body(); }, m_config.core_id);
}

void StatsTask::body()
{
    const TickType_t period = rtos_util::msToTicksCeil(m_config.period_ms);
    TickType_t last = xTaskGetTickCount();
    while (m_task.sleepUntil(last, period)) {
        print();
    }
}

void StatsTask::print()
{
    StatsInputs in;
    in.snapshot = m_runner.snapshot();
    in.driver = m_transport.counters();
    in.hal_write_errors = m_hal.write_errors.load(std::memory_order_relaxed);
    in.hal_open_failures = m_hal.open_failures.load(std::memory_order_relaxed);
    in.link_stack_free = m_runner.stackFree();
    in.stats_stack_free = m_task.stackHighWaterMark();
    m_formatter.write(in, m_sink);
}

} // namespace drivelink::aux_runtime
