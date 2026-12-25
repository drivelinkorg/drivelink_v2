#pragma once
#include <cstddef>
#include <cstdint>
#include "core_os/memory.hpp"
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
// Move nowUs() ahead: a manually scheduled test spans seconds without waiting them out.
void skipTime(int64_t us);
// Capture memory: the capacity a later Core reports, and one failing allocation.
void setCaptureCapacity(size_t bytes);
void failNextCaptureAlloc();
// The free internal heap a later boot records (SIZE_MAX: unlimited, the default).
void setFreeInternalBytes(size_t bytes);
// The PSRAM a later boot reports (`psramMode()`; None, the default: no PSRAM).
void setPsramMode(PsramMode mode);
}
