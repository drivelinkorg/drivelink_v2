#pragma once

/// The STM32 implementations of the runtime's task-context adapters
/// ([adapters.hpp](../../../../include/drivelink/aux_runtime/adapters.hpp)),
/// on the platform's FreeRTOS, `rtos_util` and `core_os`
/// (firmware/platforms/stm32/).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "drivelink/aux_runtime/adapters.hpp"
#include "drivelink/aux_runtime/watchdog_handover.hpp"
#include "drivelink/link.hpp"
#include "rtos_sync.hpp"
#include "task_timer.hpp"

namespace drivelink::aux_runtime::stm32 {

/// A TIM5 timer-service slot that only notifies the task
/// (`rtos_util::TaskTimer`; one-shot to 1 µs, periodic from 500 µs). The
/// STM32 TaskTimer binds its task's handle when it is created, but
/// LinkRunner::start() creates and starts its poll timer before the link
/// task exists: until the task runs, create() and the starts are recorded,
/// and the target calls startDeferred() once LinkRunner::start() returned.
/// A call made from the running task (the control timer) binds at once.
class Stm32WakeTimer final : public WakeTimer {
public:
    [[nodiscard]] core_os::Err create(rtos_util::StoppableTask &task, const char *name) override;
    [[nodiscard]] core_os::Err startPeriodic(uint32_t period_us) override;
    [[nodiscard]] core_os::Err startOnce(uint32_t delay_us) override;
    [[nodiscard]] core_os::Err stop() override;
    void destroy() override;

    /// Bind to the now running task and apply a start recorded before it
    /// ran. Call from the target after LinkRunner::start() succeeded.
    [[nodiscard]] core_os::Err startDeferred();

private:
    enum class Pending : uint8_t { None, Periodic, Once };

    /// Binds the TaskTimer once the task runs: true when bound.
    bool bind();
    /// Start now, or record the start while the task isn't running.
    [[nodiscard]] core_os::Err start(Pending kind, uint32_t us);

    rtos_util::TaskTimer m_timer;
    rtos_util::StoppableTask *m_task = nullptr;
    const char *m_name = "";
    Pending m_pending = Pending::None;
    uint32_t m_pending_us = 0;
};

/// The IWDG, handed over (WatchdogHandover): the link task feeds it from
/// add() to remove(); before and after, the target's console task feeds it
/// through feedFallback(). The target starts the IWDG at boot.
class IwdgTaskWatchdog final : public TaskWatchdog {
public:
    bool add() override;
    void feed() override;
    void remove() override;

    /// The console task's feed: feeds only while the link task does not.
    void feedFallback();
    bool linkOwns() const { return m_handover.linkOwns(); }

private:
    WatchdogHandover m_handover;
};

/// The USB CDC console, written by two tasks (the console's identity, boot
/// and heartbeat lines, and the stats task's lines through LineSink) one
/// whole line at a time under one lock, so their lines never interleave.
/// Nothing blocks: a line that finds the port closed, the lock held past a
/// short wait or the CDC buffer full is dropped and counted.
class CdcLineSink final : public LineSink {
public:
    /// The longest line with its CR LF (the stats formatter's lines).
    static constexpr size_t kLineBytes = 642;

    /// The started USB CDC transport (from the console task, once).
    void attach(drivelink::link::ByteTransport &transport);
    /// One line, CR LF added. From any task; waits up to two ticks for the
    /// other writer.
    void writeLine(std::string_view line) override;
    /// The same without waiting (the link task: a refused open's line).
    void writeLineNoWait(std::string_view line);
    /// Bytes that already end in CR LF, for `connection` (the console's
    /// identity line for one connection). From any task.
    drivelink::link::WriteStatus writeRaw(drivelink::link::Connection connection, std::span<const uint8_t> bytes);
    uint32_t dropped() const { return m_dropped.load(std::memory_order_relaxed); }

private:
    void write(std::string_view line, rtos_util::Tick wait);

    std::atomic<drivelink::link::ByteTransport *> m_transport{nullptr};
    rtos_util::TimedMutex m_lock;
    std::array<uint8_t, kLineBytes> m_buf{};
    std::atomic<uint32_t> m_dropped{0};
};

/// The runner's start-up errors and warnings: kept (the last of each, and
/// counts) for the console to print on each USB connection, since the USB
/// port may not be open when they happen, and written to the sink at once.
class Stm32RunnerLog final : public RunnerLog {
public:
    explicit Stm32RunnerLog(CdcLineSink &sink) : m_sink(sink) {}
    void error(const char *what, core_os::Err err) override;
    void warning(const char *what) override;

    /// Write the kept lines again (the console, on a new connection).
    void replay();

private:
    static constexpr size_t kTextBytes = 96;
    void keep(std::array<char, kTextBytes> &slot, const char *prefix, const char *what, core_os::Err err,
              bool with_err);

    CdcLineSink &m_sink;
    rtos_util::TimedMutex m_lock;
    std::array<char, kTextBytes> m_error{};
    std::array<char, kTextBytes> m_warning{};
};

} // namespace drivelink::aux_runtime::stm32
