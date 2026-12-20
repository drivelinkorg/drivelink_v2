#include "drivelink/aux_runtime/stm32_adapters.hpp"

#include <cstdio>
#include <cstring>

#include "stm32_iwdg/iwdg.hpp"
#include "stoppable_task.hpp"

namespace drivelink::aux_runtime::stm32 {
namespace {

/// A line waits this long for the other writer (one CDC write).
constexpr rtos_util::Tick kLockWaitTicks = 2;

} // namespace

// --- Stm32WakeTimer ---

core_os::Err Stm32WakeTimer::create(rtos_util::StoppableTask &task, const char *name)
{
    if (m_task != nullptr || m_timer.isCreated()) {
        return -1;
    }
    m_task = &task;
    m_name = name != nullptr ? name : "";
    m_pending = Pending::None;
    (void)bind();
    return core_os::kOk;
}

bool Stm32WakeTimer::bind()
{
    if (m_timer.isCreated()) {
        return true;
    }
    if (m_task == nullptr || !m_task->isRunning()) {
        return false;
    }
    return m_timer.create(*m_task, m_name) == core_os::kOk;
}

core_os::Err Stm32WakeTimer::startPeriodic(uint32_t period_us)
{
    if (m_task == nullptr || period_us == 0U) {
        return -1;
    }
    if (!bind()) {
        if (m_task->isRunning()) {
            return -1; // no free timer slot
        }
        m_pending = Pending::Periodic;
        m_pending_us = period_us;
        return core_os::kOk;
    }
    m_pending = Pending::None;
    return m_timer.start(period_us);
}

core_os::Err Stm32WakeTimer::startOnce(uint32_t delay_us)
{
    if (m_task == nullptr) {
        return -1;
    }
    if (!bind()) {
        if (m_task->isRunning()) {
            return -1;
        }
        m_pending = Pending::Once;
        m_pending_us = delay_us;
        return core_os::kOk;
    }
    m_pending = Pending::None;
    return m_timer.startOnce(delay_us);
}

core_os::Err Stm32WakeTimer::stop()
{
    m_pending = Pending::None;
    return m_timer.isCreated() ? m_timer.stop() : core_os::kOk;
}

void Stm32WakeTimer::destroy()
{
    m_pending = Pending::None;
    m_timer.destroy();
    m_task = nullptr;
}

core_os::Err Stm32WakeTimer::startDeferred()
{
    if (!bind()) {
        return -1;
    }
    const Pending pending = m_pending;
    m_pending = Pending::None;
    switch (pending) {
    case Pending::Periodic:
        return m_timer.start(m_pending_us);
    case Pending::Once:
        return m_timer.startOnce(m_pending_us);
    case Pending::None:
        break;
    }
    return core_os::kOk;
}

// --- IwdgTaskWatchdog ---

bool IwdgTaskWatchdog::add()
{
    stm32_iwdg::feed(); // the hand-over starts with a full timeout
    m_handover.linkAdded();
    return true;
}

void IwdgTaskWatchdog::feed()
{
    if (m_handover.linkFeeds()) {
        stm32_iwdg::feed();
    }
}

void IwdgTaskWatchdog::remove()
{
    m_handover.linkRemoved();
    stm32_iwdg::feed();
}

void IwdgTaskWatchdog::feedFallback()
{
    if (m_handover.fallbackFeeds()) {
        stm32_iwdg::feed();
    }
}

// --- CdcLineSink ---

void CdcLineSink::attach(drivelink::link::ByteTransport &transport)
{
    m_transport.store(&transport, std::memory_order_release);
}

void CdcLineSink::writeLine(std::string_view line) { write(line, kLockWaitTicks); }

void CdcLineSink::writeLineNoWait(std::string_view line) { write(line, 0); }

void CdcLineSink::write(std::string_view line, rtos_util::Tick wait)
{
    drivelink::link::ByteTransport *transport = m_transport.load(std::memory_order_acquire);
    if (transport == nullptr || !m_lock.tryLock(wait)) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const size_t len = line.size() < kLineBytes - 2U ? line.size() : kLineBytes - 2U;
    std::memcpy(m_buf.data(), line.data(), len);
    m_buf[len] = '\r';
    m_buf[len + 1U] = '\n';
    const auto status = transport->writeFor(transport->connection(), std::span<const uint8_t>(m_buf.data(), len + 2U));
    m_lock.unlock();
    if (status != drivelink::link::WriteStatus::Accepted) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
    }
}

drivelink::link::WriteStatus CdcLineSink::writeRaw(drivelink::link::Connection connection,
                                                   std::span<const uint8_t> bytes)
{
    drivelink::link::ByteTransport *transport = m_transport.load(std::memory_order_acquire);
    if (transport == nullptr) {
        return drivelink::link::WriteStatus::Invalidated;
    }
    if (!m_lock.tryLock(kLockWaitTicks)) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return drivelink::link::WriteStatus::WouldBlock;
    }
    const auto status = transport->writeFor(connection, bytes);
    m_lock.unlock();
    if (status != drivelink::link::WriteStatus::Accepted) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
    }
    return status;
}

// --- Stm32RunnerLog ---

void Stm32RunnerLog::keep(std::array<char, kTextBytes> &slot, const char *prefix, const char *what, core_os::Err err,
                          bool with_err)
{
    std::array<char, kTextBytes> text{};
    if (with_err) {
        (void)std::snprintf(text.data(), text.size(), "%s%s: err=%ld", prefix, what, static_cast<long>(err));
    } else {
        (void)std::snprintf(text.data(), text.size(), "%s%s", prefix, what);
    }
    if (m_lock.tryLock(kLockWaitTicks)) {
        slot = text;
        m_lock.unlock();
    }
    m_sink.writeLine(text.data());
}

void Stm32RunnerLog::error(const char *what, core_os::Err err) { keep(m_error, "aux error: ", what, err, true); }

void Stm32RunnerLog::warning(const char *what) { keep(m_warning, "aux warning: ", what, 0, false); }

void Stm32RunnerLog::replay()
{
    std::array<char, kTextBytes> error{};
    std::array<char, kTextBytes> warning{};
    if (!m_lock.tryLock(kLockWaitTicks)) {
        return;
    }
    error = m_error;
    warning = m_warning;
    m_lock.unlock();
    if (error[0] != '\0') {
        m_sink.writeLine(error.data());
    }
    if (warning[0] != '\0') {
        m_sink.writeLine(warning.data());
    }
}

} // namespace drivelink::aux_runtime::stm32
