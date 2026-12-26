#pragma once

/// A low-priority task that writes the stats lines ([stats.hpp](stats.hpp))
/// every period. It reads the link task's snapshot and atomic counters only:
/// nothing on the link path formats or logs.

#include <atomic>
#include <cstdint>

#include "core_os/types.hpp"
#include "drivelink/aux_runtime/adapters.hpp"
#include "drivelink/aux_runtime/link_runner.hpp"
#include "drivelink/aux_runtime/stats.hpp"
#include "drivelink/aux_runtime/transport.hpp"
#include "stoppable_task.hpp"

namespace drivelink::aux_runtime {

/// The Hal's error counters the `aux driver:` line prints.
struct HalCounters {
    const std::atomic<uint32_t> &write_errors;
    const std::atomic<uint32_t> &open_failures;
};

class StatsTask {
public:
    struct Config {
        uint32_t period_ms = 5000;
        /// vsnprintf with many arguments: 3 KiB left 940 bytes free on the S3 bench.
        uint32_t stack_bytes = 4096;
        uint32_t priority = 2;
        int32_t core_id = 0;
    };

    StatsTask(const LinkRunner &runner, const Transport &transport, const HalCounters &hal, LineSink &sink,
              const Config &config)
        : m_runner(runner), m_transport(transport), m_hal(hal), m_sink(sink), m_config(config)
    {
    }

    StatsTask(const StatsTask &) = delete;
    StatsTask &operator=(const StatsTask &) = delete;

    /// Start the task. Returns the platform error on a failure.
    [[nodiscard]] core_os::Err start();

private:
    void body();
    void print();

    const LinkRunner &m_runner;
    const Transport &m_transport;
    HalCounters m_hal;
    LineSink &m_sink;
    Config m_config;
    StatsFormatter m_formatter;
    rtos_util::StoppableTask m_task;
};

} // namespace drivelink::aux_runtime
