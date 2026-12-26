#include "stm32_core_os/timer_service.hpp"
#include "stm32_core_os/priorities.hpp"

#include "core_os/clock.hpp"
#include "stm32_device.h"
#include "stoppable_task.hpp"
#include "tick_util.hpp"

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
    bool retiring = false;
    bool latest_dispatch = false;
    uint32_t generation = 0;
    uint64_t pending_deadline = 0;
    uint64_t dispatch_deadline = 0;
};

class IrqLock {
public:
    IrqLock() : m_mask(__get_BASEPRI()) {
        __set_BASEPRI_MAX(configMAX_SYSCALL_INTERRUPT_PRIORITY);
        __DSB();
        __ISB();
    }
    ~IrqLock() { portCLEAR_INTERRUPT_MASK_FROM_ISR(m_mask); }
private:
    uint32_t m_mask;
};

TimerQueue<kCapacity> queue;
uint32_t next_generation = 0;
std::array<Delivery, kCapacity> delivery{};
rtos_util::StoppableTask service;
TaskHandle_t service_handle = nullptr;
std::atomic<uint32_t> service_progress{0};
std::atomic<uint32_t> alarm_latency_us{0};

/// Called with interrupts masked. Compare only within the next counter turn.
void rearm(bool in_timer_irq = false)
{
    TIM5->DIER = TIM5->DIER & ~TIM_DIER_CC1IE;
    TIM5->SR = ~TIM_SR_CC1IF;
    const uint64_t next = queue.next();
    const auto now = static_cast<uint64_t>(core_os::nowUs());
    if (next <= now && !in_timer_irq) {
        NVIC_SetPendingIRQ(TIM5_IRQn);
    } else if (next <= now || next - now <= UINT32_MAX) {
        // Put a floor on successive IRQs when a batch runs past its next
        // deadline. Absolute deadlines and elapsed counts stay in the queue.
        const auto compare = in_timer_irq && next <= now + 50 ? now + 50 : next;
        TIM5->CCR1 = static_cast<uint32_t>(compare);
        TIM5->DIER = TIM5->DIER | TIM_DIER_CC1IE;
        if (static_cast<uint64_t>(core_os::nowUs()) >= compare) {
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
        service.waitForNotification(rtos_util::msToTicksCeil(100));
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
                if (entry.retiring) {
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
    return service.start("timer_service", 3072, priority::kTimerService, serviceBody) == 0;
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

bool startCallbackTimer(CallbackTimerId& id, uint32_t delay, uint32_t period,
                        core_os::OneShotFn fn, void* ctx, bool replace)
{
    if (!fn || (period && period < kMinPeriodicUs)) {
        return false;
    }
    for (;;) {
        {
            IrqLock lock;
            if (id.slot < kCapacity && id.matches(delivery[id.slot].generation)) {
                auto& entry = delivery[id.slot];
                if (!replace || entry.retiring) {
                    return false;
                }
                const bool self = xTaskGetCurrentTaskHandle() == service_handle;
                if (!entry.running || self) {
                    entry.fn = fn;
                    entry.ctx = ctx;
                    entry.pending = false;
                    queue.arm(id.slot, static_cast<uint64_t>(core_os::nowUs()) + delay, period);
                    rearm();
                    return true;
                }
            } else {
                const auto slot = queue.reserve();
                if (slot == kNoTimer) {
                    return false;
                }
                if (++next_generation == 0) {
                    ++next_generation;
                }
                id = {slot, next_generation};
                delivery[slot] = {.fn = fn, .ctx = ctx, .generation = id.generation};
                queue.arm(slot, static_cast<uint64_t>(core_os::nowUs()) + delay, period);
                rearm();
                return true;
            }
        }
        // External replacement fences the previous dispatch, including any
        // rearm it requested. Cancellation retains the token until it exits.
        cancelCallbackTimer(id);
    }
}

void cancelCallbackTimer(const CallbackTimerId& id)
{
    CallbackTimerId target;
    {
        IrqLock lock;
        target = id;
        if (target.slot >= kCapacity || !target.matches(delivery[target.slot].generation)) {
            return;
        }
        auto& entry = delivery[target.slot];
        queue.disarm(target.slot);
        clearPending(target.slot);
        entry.retiring = true;
        if (!entry.running) {
            entry = {};
            queue.release(target.slot);
        }
        rearm();
        if (!entry.running || xTaskGetCurrentTaskHandle() == service_handle) {
            return;
        }
    }
    for (;;) {
        {
            IrqLock lock;
            if (!target.matches(delivery[target.slot].generation)) {
                return;
            }
        }
        vTaskDelay(1);
    }
}

bool armTimer(uint8_t slot, uint32_t delay, uint32_t period)
{
    IrqLock lock;
    if ((period && period < kMinPeriodicUs) || !queue.arm(slot, static_cast<uint64_t>(core_os::nowUs()) + delay, period)) {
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
    IrqLock lock;
    clearPending(slot);
    delivery[slot] = {};
    queue.release(slot);
    rearm();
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
    bool wake_service = false;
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
            wake_service = true;
        }
    }
    if (wake_service && service_handle) {
        vTaskNotifyGiveFromISR(service_handle, &woken);
    }
    rearm(true);
}

uint32_t takeTaskTimerElapsed(const std::atomic<uint8_t>& slot_id)
{
    IrqLock lock;
    const uint8_t slot = slot_id.load(std::memory_order_relaxed);
    if (slot == kNoTimer || !delivery[slot].due) {
        return 0;
    }
    auto& entry = delivery[slot];
    if (entry.task != xTaskGetCurrentTaskHandle()) {
        return 0;
    }
    const auto elapsed = entry.due->exchange(0, std::memory_order_relaxed);
    if (elapsed) {
        for (auto& other : delivery) {
            if (other.task == entry.task) {
                other.latest_dispatch = false;
            }
        }
        entry.dispatch_deadline = entry.pending_deadline;
        entry.latest_dispatch = true;
    }
    return elapsed;
}

uint64_t currentTimerDeadlineUs()
{
    const auto task = xTaskGetCurrentTaskHandle();
    IrqLock lock;
    for (const auto& entry : delivery) {
        if ((entry.task == task && entry.latest_dispatch) || (task == service_handle && entry.running)) {
            return entry.dispatch_deadline;
        }
    }
    return 0;
}

uint32_t alarmLatencyUs() { return alarm_latency_us.load(std::memory_order_relaxed); }
uint32_t timerServiceProgress() { return service_progress.load(std::memory_order_relaxed); }
uint32_t timerServiceStackFreeBytes() { return service.stackHighWaterMark(); }

}  // namespace stm32_core_os
