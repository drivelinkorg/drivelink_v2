#include "stm32_core_os/watchdog.hpp"

#include "FreeRTOS.h"
#include "task.h"

#include "core_os/clock.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "stm32h7xx_ll_iwdg.h"
#include "stoppable_task.hpp"
#include "target/memory_map.hpp"

namespace stm32_core_os {
namespace {

WatchdogSupervisor<32> participants;
rtos_util::StoppableTask task;

void supervise()
{
    while (!task.stopRequested()) {
        stm32_boot::WatchdogName name{};
        taskENTER_CRITICAL();
        const auto expired = participants.expired(core_os::nowUs(), name);
        if (expired) {
            namespace mem = target_stm32h723::mem;
            stm32_boot::HandoffBlock block{};
            stm32_boot::copyHandoffFromVolatile(*mem::handoffBlock(), block);
            stm32_boot::recordSupervisorWatchdog(block, name);
            stm32_cm7::writeHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
        }
        taskEXIT_CRITICAL();
        if (expired) {
            return;  // The loader-started IWDG resets the system.
        }
        LL_IWDG_ReloadCounter(IWDG1);
        task.sleepFor(pdMS_TO_TICKS(100));
    }
}

}  // namespace

bool startWatchdog()
{
    return task.start("watchdog", 3072, configMAX_PRIORITIES - 1, supervise) == 0;
}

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
    participants.remove(participant);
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
