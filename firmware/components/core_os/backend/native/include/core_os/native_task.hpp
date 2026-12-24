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
