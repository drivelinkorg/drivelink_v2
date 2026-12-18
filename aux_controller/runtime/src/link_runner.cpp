#include "drivelink/aux_runtime/link_runner.hpp"

#include "core_os/clock.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tick_util.hpp"

namespace drivelink::aux_runtime {
namespace {

/// A configuration the runner refuses (the platform names it as a failure).
constexpr core_os::Err kBadConfig = -1;

} // namespace

LinkRunner::~LinkRunner()
{
    m_adapters.poll_timer.destroy();
    // The link task destroys its control timer before its task handle goes away.
    m_task.stop();
}

core_os::Err LinkRunner::start()
{
    const uint32_t poll_period_us = pollPeriodUs(m_config.poll_hz);
    if (poll_period_us == 0) {
        m_adapters.log.error("link start: poll_hz must be 1 to 1000000", kBadConfig);
        return kBadConfig;
    }
    core_os::Err err = m_adapters.control_timer.create(m_task, "aux_control");
    if (err == core_os::kOk) {
        err = m_adapters.poll_timer.create(m_task, "aux_poll");
    }
    if (err == core_os::kOk) {
        err = m_adapters.poll_timer.startPeriodic(poll_period_us);
    }
    if (err == core_os::kOk) {
        err = m_task.start("aux_link", m_config.stack_bytes, m_config.priority, [this] { body(); },
                           m_config.core_id);
    }
    if (err != core_os::kOk) {
        m_adapters.poll_timer.destroy();
        m_adapters.control_timer.destroy();
        m_adapters.log.error("link start", err);
    }
    return err;
}

void LinkRunner::body()
{
    m_wake.bind(xTaskGetCurrentTaskHandle());
    const core_os::Err err = m_transport.start(m_slave, m_wake);
    if (err != core_os::kOk) {
        // No transport: the slave never runs, so every output stays off.
        m_adapters.log.error("transport start", err);
        m_wake.bind(nullptr);
        m_adapters.control_timer.destroy();
        return;
    }
    {
        CriticalGuard guard(m_snapshot_lock);
        m_snapshot.transport_started = true;
    }
    const bool on_wdt = m_adapters.watchdog.add();
    if (!on_wdt) {
        m_adapters.log.warning("link task is not on the task watchdog");
    }

    WakeTimer &control_timer = m_adapters.control_timer;
    m_schedule.start(core_os::nowUs());
    while (!m_task.stopRequested()) {
        (void)ulTaskNotifyTake(pdTRUE, rtos_util::msToTicksCeil(RunnerSchedule::kMaxSleepMs));
        ++m_wakes;
        const int64_t now = core_os::nowUs();
        m_transport.service(now);
        if (m_slave.poll(linkTime(core_os::nowUs()))) {
            m_transport.replyChanged(core_os::nowUs());
        }
        const auto control_now = linkTime(core_os::nowUs());
        m_schedule.scheduleControl(m_slave.channels().nextControlDeadline(control_now), control_now,
                                   [&control_timer](uint32_t delay) {
                                       return (delay == 0U ? control_timer.stop() : control_timer.startOnce(delay)) ==
                                              core_os::kOk;
                                   });
        const int64_t end = core_os::nowUs();
        uint32_t max_service_us = 0;
        const bool snapshot_due = m_schedule.endService(now, end, max_service_us);
        if (on_wdt) {
            m_adapters.watchdog.feed();
        }
        if (snapshot_due) {
            takeSnapshot(max_service_us);
        }
    }
    if (on_wdt) {
        m_adapters.watchdog.remove();
    }
    m_wake.bind(nullptr);
    m_adapters.control_timer.destroy();
}

void LinkRunner::takeSnapshot(uint32_t max_service_us)
{
    LinkSnapshot s;
    s.counters = m_slave.counters();
    s.stats = m_slave.stats();
    s.control = m_slave.channels().controlTiming();
    s.active_epoch = m_slave.activeEpoch();
    s.wire_epoch = m_slave.wireEpoch();
    s.pending_switch = m_slave.pendingLayoutSwitch();
    s.watchdog_tripped = m_slave.channels().watchdogTripped();
    s.wakes = m_wakes;
    s.max_service_us = max_service_us;
    s.timer_errors = m_schedule.timerErrors();
    s.transport_started = true;
    CriticalGuard guard(m_snapshot_lock);
    m_snapshot = s;
}

LinkSnapshot LinkRunner::snapshot() const
{
    CriticalGuard guard(m_snapshot_lock);
    return m_snapshot;
}

} // namespace drivelink::aux_runtime
