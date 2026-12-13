#pragma once

#include "stm32_core_os/watchdog_supervisor.hpp"

namespace stm32_core_os {

bool startWatchdog();
// Run a short retained-state update only if supervision is still healthy.
bool commitStartupHealth(void (*publish)());
uint32_t watchdogStackFreeBytes();
Participant watch(const char* name, uint64_t limit_us);
void unwatch(Participant participant);
void beat(Participant participant);
void retimeWatchdog(Participant participant, uint64_t limit_us);

}  // namespace stm32_core_os
