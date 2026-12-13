#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <atomic>
#include <mutex>
#include <semaphore>
#include <thread>

#include "core_os/clock.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32h7xx.h"
#include "stoppable_task.hpp"

namespace {

TimerRegisters registers;
std::recursive_mutex irq_lock;
thread_local uint32_t interrupt_mask = 0;
thread_local int test_task = 0;
thread_local TaskHandle_t current_task = &test_task;
thread_local unsigned service_checks = 0;
std::function<void()> service;
std::atomic<uint64_t> time_us{0};
std::atomic<unsigned> irq_pending{0};
std::atomic<unsigned> fence_waits{0};
int service_task;
unsigned wakes = 0;

void runService()
{
    auto previous = current_task;
    current_task = &service_task;
    service_checks = 0;
    service();
    current_task = previous;
}

void expireAt(uint64_t now)
{
    time_us = now;
    BaseType_t woken = pdFALSE;
    stm32_core_os::timerInterrupt(now, woken);
}

}  // namespace

TimerRegisters* const TIM5 = &registers;
int64_t core_os::nowUs() { return time_us.load(); }
uint32_t __get_BASEPRI() { return interrupt_mask; }
void __set_BASEPRI_MAX(uint32_t mask) { irq_lock.lock(); interrupt_mask = mask; }
void portCLEAR_INTERRUPT_MASK_FROM_ISR(uint32_t mask) { interrupt_mask = mask; irq_lock.unlock(); }
TaskHandle_t xTaskGetCurrentTaskHandle() { return current_task; }
void vTaskNotifyGiveFromISR(TaskHandle_t, BaseType_t* woken) { ++wakes; *woken = pdTRUE; }
void vTaskDelay(TickType_t)
{
    fence_waits.fetch_add(1);
    fence_waits.notify_all();
    std::this_thread::yield();
}
void NVIC_SetPendingIRQ(int) { ++irq_pending; }
int rtos_util::StoppableTask::start(const char*, uint32_t, int, std::function<void()> body)
{
    service = std::move(body);
    return 0;
}
bool rtos_util::StoppableTask::stopRequested() const { return service_checks++ != 0; }

using namespace stm32_core_os;

TEST_CASE("TIM5 adapter coalesces and reports the most recently consumed timer for a task")
{
    std::atomic<uint32_t> first_due{0}, second_due{0};
    const std::atomic<uint8_t> first{reserveTaskTimer(current_task, first_due)};
    const std::atomic<uint8_t> second{reserveTaskTimer(current_task, second_due)};
    time_us = 0xfffffff0;
    REQUIRE(armTimer(first, 500, 500));
    REQUIRE(armTimer(second, 250, 0));
    CHECK_FALSE(armTimer(first, 1, 1));
    CHECK(registers.CCR1 == 234);
    registers.SR.bits = TIM_SR_UIF | TIM_SR_CC1IF;
    expireAt(0x1'0000'05cc);
    CHECK((registers.SR.bits & TIM_SR_UIF) == TIM_SR_UIF);
    CHECK(takeTaskTimerElapsed(second) == 1);
    CHECK(currentTimerDeadlineUs() == 0x1'0000'00ea);
    CHECK(takeTaskTimerElapsed(first) == 3);
    CHECK(currentTimerDeadlineUs() == 0x1'0000'01e4);
    stopTimer(first);
    expireAt(0x1'0000'0fff);
    CHECK(takeTaskTimerElapsed(first) == 0);
    releaseTimer(first);
    releaseTimer(second);
}

TEST_CASE("Self cancellation leaves a fence for an external caller")
{
    REQUIRE(startTimerService());
    runService();
    struct Context {
        CallbackTimerId id;
        std::binary_semaphore entered{0};
        std::binary_semaphore resume{0};
        std::atomic<bool> returned{false};
    } context;

    REQUIRE(startCallbackTimer(context.id, 0, 0, [](void* pointer) {
        auto& ctx = *static_cast<Context*>(pointer);
        cancelCallbackTimer(ctx.id);
        ctx.entered.release();
        ctx.resume.acquire();
        ctx.returned.store(true);
    }, &context, false));
    expireAt(time_us);
    std::thread dispatcher(runService);
    context.entered.acquire();
    fence_waits.store(0);
    std::atomic<bool> fenced{false};
    std::thread canceller([&] {
        cancelCallbackTimer(context.id);
        fenced.store(context.returned.load());
        fence_waits.fetch_add(1);
        fence_waits.notify_all();
    });
    fence_waits.wait(0);
    context.resume.release();
    dispatcher.join();
    canceller.join();
    CHECK(fenced.load());

    unsigned calls = 0;
    auto previous = context.id;
    REQUIRE(startCallbackTimer(context.id, 0, 0, [](void* p) { ++*static_cast<unsigned*>(p); }, &calls, true));
    CHECK(context.id.slot == previous.slot);
    CHECK(context.id.generation != previous.generation);
    cancelCallbackTimer(previous);
    expireAt(time_us);
    runService();
    CHECK(calls == 1);
    cancelCallbackTimer(context.id);
}

TEST_CASE("Pending callbacks are discarded on cancellation or restart and slots can be reused")
{
    REQUIRE(startTimerService());
    runService();
    unsigned first = 0;
    unsigned second = 0;
    const auto callback = [](void* p) { ++*static_cast<unsigned*>(p); };
    CallbackTimerId timers[32]{};
    for (auto& timer : timers) {
        REQUIRE(startCallbackTimer(timer, 0, 0, callback, &first, false));
    }
    CallbackTimerId extra{};
    CHECK_FALSE(startCallbackTimer(extra, 0, 0, callback, &first, false));
    expireAt(time_us);
    cancelCallbackTimer(timers[0]);
    REQUIRE(startCallbackTimer(extra, 500, 0, callback, &second, false));
    REQUIRE(startCallbackTimer(timers[1], 500, 0, callback, &second, true));
    runService();
    CHECK(first == 30);
    CHECK(second == 0);
    expireAt(time_us + 500);
    runService();
    CHECK(second == 2);
    cancelCallbackTimer(extra);
    for (auto& timer : timers) {
        cancelCallbackTimer(timer);
    }
}
