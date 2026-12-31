#pragma once
#include <cstddef>
#include <cstdint>
#include "core_os/memory.hpp"
#include "core_os/types.hpp"
#include "core_os/native_clock.hpp" // skipTime()
namespace core_os::native {
using PeriodicStartObserver = void (*)(const char *name, int8_t core, uint8_t priority);
/// Setup-only test observation; change only while all periodic tasks are stopped.
PeriodicStartObserver setPeriodicStartObserver(PeriodicStartObserver observer);
/// One-shot setup/config failure injection; -1 disables it.
void failPeriodicStartAfter(int32_t successes);
void failNextPeriodChange();
void failPeriodChangeAfter(int32_t successes);
// Deterministic tests only. Change only while all tasks/timers are stopped.
void setManualScheduling(bool manual);
bool manualScheduling();
// Call the body of the running PeriodicTask started as `name` while manual
// scheduling was on, once, on the calling thread, with `elapsed` periods.
// Drives a task that a component owns privately (CoreLink's core_cfg).
// @return false if no such task is running. The caller keeps the task from
// stopping until the call returns.
bool runManualTask(const char *name, uint32_t elapsed = 1);
/// Stands around the body of a periodic task: it runs on the task's thread, once per
/// period, and calls `body(body_ctx, elapsed)` to run the body.
using TaskWrapper = void (*)(void *ctx, TickFn body, void *body_ctx, uint32_t elapsed);
/// Tasks started as `name` from now on run inside `wrapper`; null ends that. For a task that
/// a component owns privately (CoreLink's core_cfg in the vdev). One name at a time. Call it
/// from the thread that starts the tasks; `ctx` must outlive the wrapped ones. `name` is kept.
/// A wrapped task isn't a loop, and the clock doesn't wait for it (setClockWaits()).
void wrapPeriodicTask(const char *name, TaskWrapper wrapper, void *ctx);
// Capture memory: the capacity a later Core reports, and one failing allocation.
void setCaptureCapacity(size_t bytes);
void failNextCaptureAlloc();
// The free internal heap a later boot records (SIZE_MAX: unlimited, the default).
void setFreeInternalBytes(size_t bytes);
// The PSRAM a later boot reports (`psramMode()`; None, the default: no PSRAM).
void setPsramMode(PsramMode mode);
}
