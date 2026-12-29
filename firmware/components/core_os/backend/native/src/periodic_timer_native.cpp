#include "core_os/periodic_timer.hpp"
#include "core_os/realtime.hpp"
#include "core_os/native_task.hpp"
namespace core_os {
namespace clock = rtos_util::native;
PeriodicTimer::~PeriodicTimer() { stop(); }
Err PeriodicTimer::start(const char *, uint32_t period_us, OneShotFn fn, void *ctx) {
    if (m_state.thread.joinable() || !fn || !period_us) { return -1; }
    if (native::manualScheduling()) { return kOk; }
    m_state.stop = false;
    clock::startHolder(m_state.schedule, period_us, true);
    m_state.thread = std::thread([this, fn, ctx] {
        detail::preemptOthers();
        std::unique_lock lock(m_state.mutex);
        while (!m_state.wake.waitUntil(lock, m_state.schedule.nextUs(), [this] { return m_state.stop; })) {
            if (clock::beginBody(m_state.schedule) == 0U) { continue; }
            lock.unlock();
            { RealtimeScope guard(true); fn(ctx); }
            clock::endBody(m_state.schedule);
            lock.lock();
        }
        clock::stopHolder(m_state.schedule);
    });
    return kOk;
}
void PeriodicTimer::stop() {
    { std::lock_guard lock(m_state.mutex); m_state.stop = true; }
    m_state.wake.notify();
    if (m_state.thread.joinable()) { m_state.thread.join(); }
}
}
