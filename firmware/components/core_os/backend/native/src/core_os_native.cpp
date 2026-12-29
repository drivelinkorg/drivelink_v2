// core_os, native backend: PeriodicTask and capture memory. The diag sink is
// diag's (diag/backend/native). Built by firmware/test/native and the vdev.

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <utility>
#include <tuple>
#include <atomic>
#include <array>
#include "core_os/native_task.hpp"

#include "core_os/capture_memory.hpp"
#include "core_os/memory.hpp"
#include "core_os/periodic_task.hpp"
#include "core_os/detail/periodic_checks.hpp"
#include "core_os/system_diagnostics.hpp"
#include "native_thread.hpp"

namespace core_os {

namespace {

constexpr Err kNativeError = -1;

using Clock = std::chrono::steady_clock;

std::atomic<int32_t> s_start_after{-1};
std::atomic<int32_t> s_period_after{-1};
std::atomic<bool> s_manual_scheduling{false};
native::PeriodicStartObserver s_periodic_start_observer = nullptr;
std::atomic<size_t> s_capture_capacity{kNativeCaptureBytes};
std::atomic<bool> s_capture_fail_next{false};
std::atomic<size_t> s_free_internal{SIZE_MAX};
std::atomic<PsramMode> s_psram_mode{PsramMode::None};
// Periodic tasks started under manual scheduling, for native::runManualTask.
std::mutex s_manual_mutex;
std::array<detail::PeriodicTaskState *, 32> s_manual_tasks{};
bool sameName(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    return *a == *b;
}
// native::wrapPeriodicTask, read when a task starts.
const char *s_wrapped_name = nullptr;
native::TaskWrapper s_wrapper = nullptr;
void *s_wrapper_ctx = nullptr;
// One call of a task's body, inside its wrapper if it has one.
void runBody(const detail::PeriodicTaskState &task, uint32_t elapsed)
{
    if (task.wrapper != nullptr) {
        task.wrapper(task.wrapper_ctx, task.fn, task.ctx, elapsed);
    } else {
        task.fn(task.ctx, elapsed);
    }
}

} // namespace

// Tests may override the native capture budget.
size_t captureCapacity(size_t limit_bytes)
{
    const size_t available = s_capture_capacity.load();
    return available < limit_bytes ? available : limit_bytes;
}
bool captureUsesInternalRam() { return false; }
size_t freeInternalBytes() { return s_free_internal.load(); }
PsramMode psramMode() { return s_psram_mode.load(); }
void *captureAlloc(size_t bytes)
{
    if (s_capture_fail_next.exchange(false)) { return nullptr; }
    return std::malloc(bytes ? bytes : 1);
}
void captureFree(void *ring) { std::free(ring); }
namespace native {
void setCaptureCapacity(size_t bytes) { s_capture_capacity.store(bytes); }
void failNextCaptureAlloc() { s_capture_fail_next.store(true); }
void setFreeInternalBytes(size_t bytes) { s_free_internal.store(bytes); }
void setPsramMode(PsramMode mode) { s_psram_mode.store(mode); }
}

namespace native {
void setManualScheduling(bool manual) { s_manual_scheduling.store(manual); }
PeriodicStartObserver setPeriodicStartObserver(PeriodicStartObserver observer)
{
    const auto previous = s_periodic_start_observer;
    s_periodic_start_observer = observer;
    return previous;
}
bool manualScheduling() { return s_manual_scheduling.load(); }
void wrapPeriodicTask(const char *name, TaskWrapper wrapper, void *ctx)
{
    s_wrapped_name = name;
    s_wrapper = wrapper;
    s_wrapper_ctx = ctx;
}
void failPeriodicStartAfter(int32_t successes) { s_start_after.store(successes); }
void failNextPeriodChange() { s_period_after.store(0); }
void failPeriodChangeAfter(int32_t successes) { s_period_after.store(successes); }
bool runManualTask(const char *name, uint32_t elapsed)
{
    const detail::PeriodicTaskState *found = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_manual_mutex);
        for (const auto *task : s_manual_tasks) {
            if (task != nullptr && task->running.load() && task->name != nullptr &&
                sameName(task->name, name)) {
                found = task;
                break;
            }
        }
    }
    if (found == nullptr) { return false; }
    runBody(*found, elapsed);
    return true;
}
}

// -- PeriodicTask --------------------------------------------------------------

PeriodicTask::PeriodicTask() = default;

PeriodicTask::~PeriodicTask()
{
    stop();
}

Err PeriodicTask::start(const char *name, uint32_t stack_bytes, uint8_t priority, int8_t core, uint32_t period_us,
                        TickFn fn, void *ctx, bool realtime)
{
    (void)realtime;
    if (s_start_after.load() == 0) { s_start_after.store(-1); return kNativeError; }
    if (s_start_after.load() > 0) { --s_start_after; }
    (void)name;
    (void)stack_bytes;
    (void)core;
    if (detail::checkPeriodicStart(m_state.running.load(), fn, period_us) != detail::PeriodicRefusal::None) {
        return kNativeError;
    }
    if (s_periodic_start_observer) { s_periodic_start_observer(name, core, priority); }
    m_state.fn = fn;
    m_state.ctx = ctx;
    const bool wrapped = s_wrapper != nullptr && name != nullptr && sameName(name, s_wrapped_name);
    m_state.wrapper = wrapped ? s_wrapper : nullptr;
    m_state.wrapper_ctx = s_wrapper_ctx;
    m_state.period_us.store(period_us);
    {
        std::lock_guard<std::mutex> lock(m_state.mutex);
        m_state.stop = false;
        m_state.period_changed = false;
    }
    m_state.name = name;
    m_state.running.store(true);
    if (native::manualScheduling()) {
        std::lock_guard<std::mutex> lock(s_manual_mutex);
        for (auto &slot : s_manual_tasks) {
            if (slot == nullptr) { slot = &m_state; break; }
        }
        return kOk;
    }

    detail::PeriodicTaskState *state = &m_state;
    m_state.thread = std::thread([state]() {
        detail::preemptOthers();
        auto period = std::chrono::microseconds(state->period_us.load());
        Clock::time_point next = Clock::now() + period;
        std::unique_lock<std::mutex> lock(state->mutex);
        while (!state->stop) {
            state->wake.waitUntil(lock, next, [state] { return state->stop || state->period_changed; });
            if (state->stop) {
                break;
            }
            if (state->period_changed) {
                // Restart the timer at the new period, as esp_timer_restart does.
                state->period_changed = false;
                period = std::chrono::microseconds(state->period_us.load());
                next = Clock::now() + period;
                continue;
            }
            const Clock::time_point now = Clock::now();
            if (now < next) {
                continue; // spurious wake-up
            }
            // Catch-up count: every deadline that went by since the last call.
            const auto late = now - next;
            const uint32_t elapsed = 1U + static_cast<uint32_t>(late / period);
            next += period * elapsed;
            lock.unlock();
            runBody(*state, elapsed);
            lock.lock();
        }
    });
    return kOk;
}

Err PeriodicTask::setPeriod(uint32_t period_us)
{
    if (s_period_after.load() == 0) { s_period_after.store(-1); return kNativeError; }
    if (s_period_after.load() > 0) { --s_period_after; }
    if (!detail::periodAccepted(period_us)) {
        return kNativeError;
    }
    {
        std::lock_guard<std::mutex> lock(m_state.mutex);
        m_state.period_us.store(period_us);
        m_state.period_changed = true;
    }
    m_state.wake.notify();
    return kOk;
}

void PeriodicTask::stop()
{
    if (!m_state.running.load()) {
        return;
    }
    native_backend::endThread(m_state.mutex, m_state.wake, m_state.stop, m_state.thread);
    m_state.running.store(false);
    std::lock_guard<std::mutex> lock(s_manual_mutex);
    for (auto &slot : s_manual_tasks) {
        if (slot == &m_state) { slot = nullptr; }
    }
}

void PeriodicTask::setSupervised(bool) {}

bool PeriodicTask::isRunning() const
{
    return m_state.running.load();
}

uint32_t PeriodicTask::periodUs() const
{
    return m_state.period_us.load();
}

uint32_t PeriodicTask::stackHighWaterMark() const
{
    return 0U;
}

drivelink::protocol::TaskPlacement PeriodicTask::placement() const { return {}; }

size_t fixedTaskStats(std::span<drivelink::protocol::TaskStats>) { return 0; }

drivelink::protocol::CrashRecord lastCrashRecord() { return {}; }
drivelink::protocol::HeapStats heapStats() { return {}; }

} // namespace core_os
