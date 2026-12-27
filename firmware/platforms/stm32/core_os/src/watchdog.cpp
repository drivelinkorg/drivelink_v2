#include "stm32_core_os/watchdog.hpp"
#include "stm32_core_os/priorities.hpp"

#include "FreeRTOS.h"
#include "task.h"

#include "core_os/clock.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "stm32_iwdg/iwdg.hpp"
#include "stoppable_task.hpp"
#include "target/memory_map.hpp"
#include "tick_util.hpp"

namespace stm32_core_os {
namespace {

WatchdogSupervisor<32> participants;
rtos_util::StoppableTask task;

TickType_t last_tick;
uint64_t last_timer_us;

bool checkSupervision()
{
    const TickType_t ticks = xTaskGetTickCount();
    const uint64_t now = core_os::nowUs();
    const auto tick_delta = static_cast<TickType_t>(ticks - last_tick);
    const auto elapsed = uint64_t{tick_delta} * 1'000'000 / configTICK_RATE_HZ;
    stm32_boot::WatchdogName name{};
    using Health = WatchdogSupervisor<32>::Health;
    const auto health = participants.check(now, watchdogClockAdvances(now - last_timer_us, elapsed), name);
    if (health == Health::Healthy) {
        if (elapsed >= 40'000) {
            last_tick = ticks;
            last_timer_us = now;
        }
        return true;
    }
    if (health == Health::Expired) {
        return false;
    }
    namespace mem = target_stm32h723::mem;
    stm32_boot::HandoffBlock block{};
    stm32_cm7::readHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    stm32_boot::recordSupervisorWatchdog(block, name);
    stm32_cm7::writeHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    return false;
}

void supervise()
{
    while (!task.stopRequested()) {
        taskENTER_CRITICAL();
        const bool healthy = checkSupervision();
        taskEXIT_CRITICAL();
        if (!healthy) {
            return;
        }
        stm32_iwdg::feed();
        task.sleepFor(rtos_util::msToTicksCeil(100));
    }
}

}  // namespace

bool startWatchdog()
{
    last_tick = xTaskGetTickCount();
    last_timer_us = core_os::nowUs();
    return task.start("watchdog", 3072, priority::kWatchdog, supervise) == 0;
}

bool commitStartupHealth(void (*publish)())
{
    taskENTER_CRITICAL();
    const bool healthy = checkSupervision();
    if (healthy) {
        publish();
    }
    taskEXIT_CRITICAL();
    return healthy;
}

uint32_t watchdogStackFreeBytes() { return task.stackHighWaterMark(); }

Participant watch(const char* name, uint64_t limit_us)
{
    taskENTER_CRITICAL();
    const auto participant = participants.add(name, core_os::nowUs(), limit_us);
    taskEXIT_CRITICAL();
    return participant;
}

void unwatch(Participant participant)
{
    taskENTER_CRITICAL();
    participants.remove(participant, core_os::nowUs());
    taskEXIT_CRITICAL();
}

void beat(Participant participant)
{
    taskENTER_CRITICAL();
    participants.beat(participant, core_os::nowUs());
    taskEXIT_CRITICAL();
}

void retimeWatchdog(Participant participant, uint64_t limit_us)
{
    taskENTER_CRITICAL();
    participants.retime(participant, core_os::nowUs(), limit_us);
    taskEXIT_CRITICAL();
}

}  // namespace stm32_core_os
