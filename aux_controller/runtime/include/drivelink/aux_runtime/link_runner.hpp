#pragma once

/// The link task: the one context that calls LinkSlave, its Hal and the
/// slave driver (aux_common's "one context at a time"). It sleeps on a task
/// notification; the driver's interrupts, the periodic poll timer and the
/// one-shot control timer at the next closed-loop deadline wake it. On every
/// wake it services the driver (finished transfers to LinkSlave, the next
/// reply loaded), runs LinkSlave::poll() (the watchdog, reversals and due
/// control ticks) and reprograms the control timer. It feeds the task
/// watchdog: a hung link task resets the aux, and every output goes back to
/// its reset state.
///
/// Once a second it copies LinkSlave's counters into a snapshot the stats
/// task reads under the runner's critical section.

#include <cstdint>

#include "core_os/types.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/aux_runtime/adapters.hpp"
#include "drivelink/aux_runtime/port.hpp"
#include "drivelink/aux_runtime/schedule.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"
#include "drivelink/aux_runtime/transport.hpp"
#include "stoppable_task.hpp"

namespace drivelink::aux_runtime {

class LinkRunner {
public:
    /// The task's settings (on the S3 from Kconfig).
    struct Config {
        uint32_t stack_bytes = 6144;
        uint32_t priority = 20;
        /// The periodic poll: the watchdog and reversals between exchanges.
        uint32_t poll_hz = 1000;
        /// The core to pin the task to (S3: 1), or core_os::kNoAffinity.
        int32_t core_id = core_os::kNoAffinity;
    };

    /// The platform's parts; each outlives the runner.
    struct Adapters {
        WakeTimer &poll_timer;
        WakeTimer &control_timer;
        TaskWatchdog &watchdog;
        RunnerLog &log;
    };

    LinkRunner(drivelink::aux_common::LinkSlave &slave, Transport &transport, const Config &config,
               const Adapters &adapters)
        : m_slave(slave), m_transport(transport), m_config(config), m_adapters(adapters)
    {
    }
    ~LinkRunner();

    LinkRunner(const LinkRunner &) = delete;
    LinkRunner &operator=(const LinkRunner &) = delete;

    /// Start the link task and the poll timer. LinkSlave::init() must have
    /// succeeded. Logs and returns the platform error on a failure.
    [[nodiscard]] core_os::Err start();

    LinkSnapshot snapshot() const;
    /// The link task's least free stack in bytes (0 when it isn't running).
    uint32_t stackFree() const { return m_task.stackHighWaterMark(); }

private:
    void body();
    void takeSnapshot(uint32_t max_service_us);

    drivelink::aux_common::LinkSlave &m_slave;
    Transport &m_transport;
    Config m_config;
    Adapters m_adapters;
    Wake m_wake;
    rtos_util::StoppableTask m_task;
    RunnerSchedule m_schedule;

    mutable CriticalSection m_snapshot_lock;
    LinkSnapshot m_snapshot;
    uint32_t m_wakes = 0;
};

} // namespace drivelink::aux_runtime
