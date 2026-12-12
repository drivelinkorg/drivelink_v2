#include "stm32_core_os/timer_service.hpp"

#include "core_os/clock.hpp"
#include "stm32h7xx.h"
#include "stoppable_task.hpp"

namespace stm32_core_os {
namespace {

constexpr size_t kCapacity = 32;  // Fixed cost per TIM5 interrupt.
struct Delivery {
    TaskHandle_t task = nullptr;
    std::atomic<uint32_t>* due = nullptr;
    core_os::OneShotFn fn = nullptr;
    void* ctx = nullptr;
    bool pending = false;
    bool running = false;
    bool released = false;
    uint64_t pending_deadline = 0;
    uint64_t dispatch_deadline = 0;
};

class IrqLock {
public:
    IrqLock() : m_mask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqLock() { __set_PRIMASK(m_mask); }
private:
    uint32_t m_mask;
};

TimerQueue<kCapacity> queue;
std::array<Delivery, kCapacity> delivery{};
rtos_util::StoppableTask service;
TaskHandle_t service_handle = nullptr;
std::atomic<uint32_t> service_progress{0};
std::atomic<uint32_t> alarm_latency_us{0};

/// Called with interrupts masked. Compare only within the next counter turn.
void rearm()
{
    TIM5->DIER = TIM5->DIER & ~TIM_DIER_CC1IE;
    TIM5->SR = ~TIM_SR_CC1IF;
    const uint64_t next = queue.next();
    const auto now = static_cast<uint64_t>(core_os::nowUs());
    if (next <= now) {
        NVIC_SetPendingIRQ(TIM5_IRQn);
    } else if (next - now <= UINT32_MAX) {
        TIM5->CCR1 = static_cast<uint32_t>(next);
        TIM5->DIER = TIM5->DIER | TIM_DIER_CC1IE;
        if (static_cast<uint64_t>(core_os::nowUs()) >= next) {
            NVIC_SetPendingIRQ(TIM5_IRQn);
        }
    }
}

void serviceBody()
{
    {
        IrqLock lock;
        service_handle = xTaskGetCurrentTaskHandle();
    }
    while (!service.stopRequested()) {
        service.waitForNotification(pdMS_TO_TICKS(100));
        for (uint8_t i = 0; i < kCapacity; ++i) {
            core_os::OneShotFn fn = nullptr;
            void* ctx = nullptr;
            {
                IrqLock lock;
                auto& entry = delivery[i];
                if (entry.pending) {
                    entry.pending = false;
                    entry.running = true;
                    entry.dispatch_deadline = entry.pending_deadline;
                    fn = entry.fn;
                    ctx = entry.ctx;
                }
            }
            if (fn) {
                fn(ctx);
                IrqLock lock;
                auto& entry = delivery[i];
                entry.running = false;
                if (entry.released) {
                    entry = {};
                    queue.release(i);
                }
            }
            service_progress.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void clearPending(uint8_t slot)
{
    auto& entry = delivery[slot];
    entry.pending = false;
    if (entry.due) {
        entry.due->store(0, std::memory_order_relaxed);
    }
}

}  // namespace

bool startTimerService()
{
    return service.start("timer_service", 3072, tskIDLE_PRIORITY + 5, serviceBody) == 0;
}

uint8_t reserveTaskTimer(TaskHandle_t task, std::atomic<uint32_t>& due)
{
    IrqLock lock;
    const auto slot = queue.reserve();
    if (slot != kNoTimer) {
        delivery[slot] = {.task = task, .due = &due};
    }
    return slot;
}

uint8_t reserveCallbackTimer(core_os::OneShotFn fn, void* ctx)
{
    IrqLock lock;
    const auto slot = queue.reserve();
    if (slot != kNoTimer) {
        delivery[slot] = {.fn = fn, .ctx = ctx};
    }
    return slot;
}

bool armTimer(uint8_t slot, uint32_t delay, uint32_t period)
{
    IrqLock lock;
    if (!queue.arm(slot, static_cast<uint64_t>(core_os::nowUs()) + delay, period)) {
        return false;
    }
    clearPending(slot);
    rearm();
    return true;
}

bool timerActive(uint8_t slot)
{
    IrqLock lock;
    return queue.active(slot);
}

void stopTimer(uint8_t slot)
{
    if (slot == kNoTimer) {
        return;
    }
    IrqLock lock;
    queue.disarm(slot);
    clearPending(slot);
    rearm();
}

void releaseTimer(uint8_t slot)
{
    if (slot == kNoTimer) {
        return;
    }
    {
        IrqLock lock;
        queue.disarm(slot);
        clearPending(slot);
        auto& entry = delivery[slot];
        if (!entry.running) {
            entry = {};
            queue.release(slot);
            rearm();
            return;
        }
        rearm();
        if (xTaskGetCurrentTaskHandle() == service_handle) {
            entry.released = true;
            return;
        }
    }
    for (;;) {
        {
            IrqLock lock;
            if (!delivery[slot].running) {
                delivery[slot] = {};
                queue.release(slot);
                return;
            }
        }
        vTaskDelay(1);
    }
}

void timerInterrupt(uint64_t now, BaseType_t& woken)
{
    IrqLock lock;
    const uint64_t next = queue.next();
    if (next <= now) {
        const uint64_t late = now - next;
        if (late > alarm_latency_us.load(std::memory_order_relaxed)) {
            alarm_latency_us.store(late > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(late),
                                   std::memory_order_relaxed);
        }
    }
    for (uint8_t i = 0; i < kCapacity; ++i) {
        const auto deadline = queue.deadline(i);
        const uint32_t elapsed = queue.expire(i, now);
        if (elapsed == 0) {
            continue;
        }
        auto& dst = delivery[i];
        if (dst.task) {
            const uint32_t pending = dst.due->load(std::memory_order_relaxed);
            if (!pending) {
                dst.pending_deadline = deadline;
            }
            dst.due->store(elapsed > UINT32_MAX - pending ? UINT32_MAX : pending + elapsed,
                           std::memory_order_relaxed);
            vTaskNotifyGiveFromISR(dst.task, &woken);
        } else if (dst.fn) {
            if (!dst.pending) {
                dst.pending_deadline = deadline;
            }
            dst.pending = true;
            if (service_handle) {
                vTaskNotifyGiveFromISR(service_handle, &woken);
            }
        }
    }
    rearm();
}

uint32_t takeTaskTimerElapsed(uint8_t slot)
{
    IrqLock lock;
    if (slot == kNoTimer || !delivery[slot].due) {
        return 0;
    }
    auto& entry = delivery[slot];
    if (entry.task != xTaskGetCurrentTaskHandle()) {
        return 0;
    }
    entry.dispatch_deadline = entry.pending_deadline;
    return entry.due->exchange(0, std::memory_order_relaxed);
}

uint64_t currentTimerDeadlineUs()
{
    const auto task = xTaskGetCurrentTaskHandle();
    IrqLock lock;
    for (const auto& entry : delivery) {
        if (entry.task == task || (task == service_handle && entry.running)) {
            return entry.dispatch_deadline;
        }
    }
    return 0;
}

uint32_t alarmLatencyUs() { return alarm_latency_us.load(std::memory_order_relaxed); }
uint32_t timerServiceProgress() { return service_progress.load(std::memory_order_relaxed); }

}  // namespace stm32_core_os
