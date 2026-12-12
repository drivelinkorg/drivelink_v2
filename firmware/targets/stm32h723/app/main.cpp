#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

#include "FreeRTOS.h"
#include "task.h"

#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"

#include "board_io.hpp"
#include "core_os/memory.hpp"
#include "core_os/kv_store.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"
#include "stm32_core_os/clock.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32_core_os/watchdog.hpp"
#include "stoppable_task.hpp"
#include "usb_cdc.hpp"
#include "clocks.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "mpu_config.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_boot/led_code.hpp"
#include "stm32_cm7/fault_handlers.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "target/memory_map.hpp"
#include "target_config.hpp"
#if defined(DRIVELINK_H723_BENCH_SELFTEST)
#include "m7b_bench.hpp"
#endif

extern "C" {

// FreeRTOS heap placed explicitly in AXI SRAM rather than DTCM .bss (D-85 / M7 DMA readiness).
alignas(8) uint8_t ucHeap[configTOTAL_HEAP_SIZE] DRIVELINK_AXISRAM_BSS;

void vApplicationStackOverflowHook(TaskHandle_t /*xTask*/, char* /*pcTaskName*/) {
    __asm volatile("udf #0");
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void) {
    __asm volatile("udf #0");
    for (;;) {
    }
}

}  // extern "C"

namespace {

constexpr uint32_t kTickPeriodMs = 1000u / configTICK_RATE_HZ;  // 10 ms at 100 Hz.
constexpr uint32_t kShortPressMinMs = 50u;
constexpr uint32_t kShortPressMaxMs = 1500u;
constexpr uint32_t kDfuHoldMs = 2000u;

volatile uint32_t g_clock_fail_ticks_ms = 0u;

[[noreturn]] void requestDfuAndReset() noexcept {
    __disable_irq();
    stm32_boot::HandoffBlock block{};
    if (!stm32_cm7::readHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                   block, target_stm32h723::mem::eccFlushWord())) {
        stm32_boot::initEmptyHandoff(block, 0u);
    }
    stm32_boot::prepareDfuRequest(block);
    stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                 block,
                                 target_stm32h723::mem::eccFlushWord());
    NVIC_SystemReset();
    for (;;) {
    }
}

stm32_boot::LedCode bootLedCode() noexcept {
    stm32_boot::HandoffBlock block{};
    if (!stm32_cm7::readHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                   block, target_stm32h723::mem::eccFlushWord())) {
        stm32_boot::initEmptyHandoff(block, 0u);
        stm32_boot::upgradeHandoffToBootPolicy(block);
        stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                     block,
                                     target_stm32h723::mem::eccFlushWord());
        return stm32_boot::LedCode::HealthyHeartbeat;
    }
    return stm32_boot::appBootLedCode(block);
}

bool isPeripheralResetClean() noexcept {
    if ((RCC->AHB1ENR & RCC_AHB1ENR_USB1OTGHSEN) != 0u) {
        return false;
    }
    if ((RCC->AHB4ENR & RCC_AHB4ENR_GPIOAEN) != 0u) {
        return false;
    }
    LL_AHB4_GRP1_EnableClock(LL_AHB4_GRP1_PERIPH_GPIOA);
    (void)RCC->AHB4ENR;
    const uint32_t moder_a = GPIOA->MODER;
    LL_AHB4_GRP1_DisableClock(LL_AHB4_GRP1_PERIPH_GPIOA);
    (void)RCC->AHB4ENR;
    // PA11 (bits 23:22) and PA12 (bits 25:24) must be Analog (0b11) at reset, not ROM DFU AF.
    constexpr uint32_t kUsbPinsMask = (0x3u << (11u * 2u)) | (0x3u << (12u * 2u));
    return (moder_a & kUsbPinsMask) == kUsbPinsMask;
}

[[noreturn]] void clockFailureLoop() noexcept {
    SystemCoreClockUpdate();
    const uint32_t reload = (SystemCoreClock >= 1000u) ? (SystemCoreClock / 1000u) : 64'000u;
    SysTick->CTRL = 0u;
    SysTick->LOAD = reload - 1u;
    SysTick->VAL = 0u;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;

    bool prev_pressed = false;
    uint32_t press_start_ms = 0u;

    for (;;) {
        const uint32_t now_ms = g_clock_fail_ticks_ms;
        // SysTick_Handler belongs to FreeRTOS in normal runs, so poll SysTick COUNTFLAG here.
        if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0u) {
            g_clock_fail_ticks_ms = g_clock_fail_ticks_ms + 1u;
        }
        const bool pressed = target_stm32h723::keyPressed();
        stm32_boot::LedCode active_code = stm32_boot::LedCode::ClockInitFail;
        if (pressed) {
            if (!prev_pressed) {
                press_start_ms = now_ms;
            }
            const uint32_t held_ms = now_ms - press_start_ms;
            if (held_ms >= kDfuHoldMs) {
                requestDfuAndReset();
            }
            if (held_ms >= kShortPressMaxMs) {
                active_code = stm32_boot::LedCode::DfuArming;
            }
        }
        prev_pressed = pressed;
        target_stm32h723::ledSet(stm32_boot::ledStateAt(active_code, now_ms));
    }
}

[[gnu::noinline]] void markHealthy() {
    stm32_boot::HandoffBlock block{};
    if (stm32_cm7::readHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                   block, target_stm32h723::mem::eccFlushWord())) {
#if !defined(DRIVELINK_H723_BENCH_STARVE) && !defined(DRIVELINK_H723_BENCH_TIM5_STALL)
        if (block.version >= stm32_boot::kHandoffNamedWatchdogVersion &&
            block.size >= stm32_boot::kHandoffNamedWatchdogSize) {
            block.bench_starve = 0;
        }
#endif
        stm32_boot::markStartupHealthy(block);
        stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                      block, target_stm32h723::mem::eccFlushWord());
    }
}

#if defined(DRIVELINK_H723_BENCH_STARVE) || defined(DRIVELINK_H723_BENCH_TIM5_STALL)
bool armWatchdogTest(stm32_boot::LedCode& led, uint32_t marker, const stm32_boot::WatchdogName& expected)
{
    namespace mem = target_stm32h723::mem;
    taskENTER_CRITICAL();
    stm32_boot::HandoffBlock block{};
    (void)stm32_cm7::readHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    stm32_boot::upgradeHandoffToNamedWatchdog(block);
    const bool inject = block.bench_starve != marker;
    if (inject) {
        block.bench_starve = marker;
        stm32_boot::refreshHandoffCrc(block);
        stm32_cm7::writeHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    } else {
        const bool named_watchdog = (block.reset_flags & RCC_RSR_IWDG1RSTF) != 0u &&
            (block.boot_flags & stm32_boot::kBootFlagNamedWatchdog) != 0u &&
            block.reset_intent == static_cast<uint32_t>(stm32_boot::ResetIntent::None) &&
            stm32_boot::readWatchdogName(block) == expected;
        led = named_watchdog ? stm32_boot::LedCode::CrashWatchdog : stm32_boot::LedCode::SelfTestFail;
    }
    taskEXIT_CRITICAL();
    return inject;
}
#endif

// M7c will expose these through the structured diagnostics service.
struct RuntimeStats {
    uint32_t main_stack;
    uint32_t idle_stack;
    uint32_t usb_stack;
    uint32_t rx_stack;
    uint32_t tx_stack;
    uint32_t watchdog_stack;
    uint32_t timer_service_stack;
    size_t free_heap;
    size_t min_free_heap;
    uint32_t tim5_max_overflow_latency_us;
    uint32_t tim5_max_alarm_latency_us;
    uint32_t usb_restarts_attempted;
    uint32_t usb_restarts_failed;
    uint32_t usb_last_restart_us;
    uint32_t usb_max_restart_us;
    uint32_t usb_bus_resets;
    uint32_t usb_suspends;
    uint32_t usb_queue_overflows;
    uint8_t usb_lifecycle_state;
};

// Application-lifetime runtime owner placed in static DTCM .bss outside the MSP
// region. FreeRTOS resets MSP to _estack on vTaskStartScheduler(), reclaiming
// main()'s startup stack for interrupts; objects referenced after scheduler start
// must never reside on main()'s stack.
class AppRuntime {
public:
    explicit AppRuntime(stm32_boot::LedCode boot_led_code) noexcept
        : m_boot_led_code(boot_led_code) {
        s_instance = this;
    }

    AppRuntime(const AppRuntime&) = delete;
    AppRuntime& operator=(const AppRuntime&) = delete;

    bool start() noexcept {
        return m_main_task.start("h723_main", 4608, tskIDLE_PRIORITY + 1, [this] { run(); }) == 0;
    }

private:
    static void onTimeReplyError(drivelink::link::TimeReplyError error) {
        if (s_instance == nullptr) {
            return;
        }
        auto& counter = error == drivelink::link::TimeReplyError::BadRequest
            ? s_instance->m_bad_time_requests
            : s_instance->m_dropped_time_replies;
        counter.fetch_add(1, std::memory_order_relaxed);
    }

    void run();

    static inline AppRuntime* s_instance = nullptr;
    stm32_boot::LedCode m_boot_led_code;
    rtos_util::StoppableTask m_main_task;
    std::unique_ptr<drivelink::link::Link> m_link;
    drivelink::link::CallbackRegistration m_time_registration;
    volatile RuntimeStats m_stats{};
    core_os::KvInitResult m_storage_init{};
#if defined(DRIVELINK_H723_BENCH_SELFTEST)
    target_stm32h723::StorageTimingBench m_selftest;
#endif
    std::atomic<uint32_t> m_bad_time_requests{0};
    std::atomic<uint32_t> m_dropped_time_replies{0};
};

AppRuntime& createAppRuntime(stm32_boot::LedCode boot_led_code) noexcept {
    alignas(AppRuntime) static std::byte storage[sizeof(AppRuntime)];
    return *new (storage) AppRuntime(boot_led_code);
}

void AppRuntime::run() {
    namespace link = drivelink::link;
    namespace os = stm32_core_os;
    constexpr uint64_t kWorkerLimitUs = 1'000'000;
    // Blank initialization scans 2 MiB and formats two littlefs metadata
    // sectors. Allow their worst-case erase times and scheduler delays.
    const auto main_watch = os::watch("h723_main", 5'000'000);
    if (!main_watch || !os::startWatchdog()) {
        __asm volatile("udf #0");
    }
    m_storage_init = core_os::kvInit();
    os::beat(main_watch);
#if defined(DRIVELINK_H723_BENCH_LATE_START)
    // Complete setup after the supervisor's software deadline and while
    // IWDG is still counting. The loader should hold on the third attempt.
    vTaskDelay(pdMS_TO_TICKS(6000));
#endif
    const auto rx_watch = os::watch("link_rx", kWorkerLimitUs);
    const auto tx_watch = os::watch("link_tx", kWorkerLimitUs);
    const auto usb_watch = os::watch("usb_service", kWorkerLimitUs);
    const auto timer_watch = os::watch("timer_service", kWorkerLimitUs);
    if (!rx_watch || !tx_watch || !usb_watch || !timer_watch) {
        __asm volatile("udf #0");
    }
    if (!os::startTimerService()) {
        __asm volatile("udf #0");
    }
    auto usb = target_stm32h723::startUsbCdc();
    constexpr link::Config config{
        drivelink::protocol::kMaxPayload, 8, 2,
        {"link_rx", 3072, tskIDLE_PRIORITY + 2},
        {"link_tx", 3072, tskIDLE_PRIORITY + 2},
    };
    // Constructed once on the setup task so RX/TX workspaces live in AXI SRAM
    // for the lifetime of the firmware, owned by AppRuntime outside MSP.
    m_link = std::make_unique<link::Link>(std::move(usb), config);
    if (!m_link || !m_link->isValid()) {
        __asm volatile("udf #0");
    }
    if (link::registerTimeResponder(*m_link, m_time_registration, &AppRuntime::onTimeReplyError) !=
        link::Result::Ok) {
        __asm volatile("udf #0");
    }
    // An allocated task handle does not establish that its body is working.
    // Each required worker must complete a unit of work or an idle pass.
    const auto workers_started = xTaskGetTickCount();
    for (;;) {
        const auto link_progress = m_link->workerProgress();
        if (link_progress.rx != 0 && link_progress.tx != 0 &&
            target_stm32h723::usbCdcStats().progress != 0 && os::timerServiceProgress() != 0) {
            break;
        }
        if (xTaskGetTickCount() - workers_started >= pdMS_TO_TICKS(1000)) {
            return;  // The missed participant deadline will expire with startup pending.
        }
        vTaskDelay(1);
    }
    os::beat(rx_watch);
    os::beat(tx_watch);
    os::beat(usb_watch);
    os::beat(timer_watch);
    if (!os::commitStartupHealth(&markHealthy)) {
        return;  // Keep the startup guard pending until IWDG resets the app.
    }
    os::beat(main_watch);
    os::retimeWatchdog(main_watch, kWorkerLimitUs);

#if defined(DRIVELINK_H723_BENCH_SELFTEST)
    const bool show_selftest = m_selftest.start(m_storage_init);
    bool show_timing = false;
    uint32_t display_start_ms = 0u;
    if (!show_selftest) {
        m_boot_led_code = stm32_boot::LedCode::SelfTestFail;
    }
#endif
#if defined(DRIVELINK_H723_BENCH_STARVE)
    const bool inject_starve = armWatchdogTest(m_boot_led_code, 0x53545256u, {'l','i','n','k','_','r','x'});
#else
    constexpr bool inject_starve = false;
#endif
#if defined(DRIVELINK_H723_BENCH_TIM5_STALL)
    if (armWatchdogTest(m_boot_led_code, 0x54494D35u, {'t','i','m','5','_','c','l','o','c','k'})) {
        TIM5->CR1 = TIM5->CR1 & ~TIM_CR1_CEN;
    }
#endif
    // A failed KV probe or mount keeps CDC and K1 recovery available.
    auto link_progress = m_link->workerProgress();
    auto usb_progress = target_stm32h723::usbCdcStats().progress;
    auto timer_progress = os::timerServiceProgress();
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t elapsed_ms = 0u;
    bool prev_pressed = false;
    uint32_t press_start_ms = 0u;

    while (!m_main_task.stopRequested()) {
        const auto current_link = m_link->workerProgress();
        const auto usb_diag = target_stm32h723::usbCdcStats();
        const auto current_timer = os::timerServiceProgress();
        if (!inject_starve && current_link.rx != link_progress.rx) {
            os::beat(rx_watch);
        }
        if (current_link.tx != link_progress.tx) {
            os::beat(tx_watch);
        }
        if (usb_diag.progress != usb_progress) {
            os::beat(usb_watch);
        }
        if (current_timer != timer_progress) {
            os::beat(timer_watch);
        }
        link_progress = current_link;
        usb_progress = usb_diag.progress;
        timer_progress = current_timer;
        if (elapsed_ms % 1000 == 0) {
            const auto link_stack = m_link->stackHighWater();
            const auto clock_diag = stm32_core_os::clockDiagnostics();
            m_stats.main_stack = uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
            m_stats.idle_stack = uxTaskGetStackHighWaterMark(xTaskGetIdleTaskHandle()) * sizeof(StackType_t);
            m_stats.usb_stack = target_stm32h723::usbStackFreeBytes();
            m_stats.rx_stack = link_stack.rx_free;
            m_stats.tx_stack = link_stack.tx_free;
            m_stats.watchdog_stack = os::watchdogStackFreeBytes();
            m_stats.timer_service_stack = os::timerServiceStackFreeBytes();
            m_stats.free_heap = core_os::freeInternalBytes();
            m_stats.min_free_heap = xPortGetMinimumEverFreeHeapSize();
            m_stats.tim5_max_overflow_latency_us = clock_diag.max_isr_latency_us;
            m_stats.tim5_max_alarm_latency_us = clock_diag.max_alarm_latency_us;
            m_stats.usb_restarts_attempted = usb_diag.restarts_attempted;
            m_stats.usb_restarts_failed = usb_diag.restarts_failed;
            m_stats.usb_last_restart_us = usb_diag.last_restart_us;
            m_stats.usb_max_restart_us = usb_diag.max_restart_us;
            m_stats.usb_bus_resets = usb_diag.bus_resets;
            m_stats.usb_suspends = usb_diag.suspends;
            m_stats.usb_queue_overflows = usb_diag.queue_overflows;
            m_stats.usb_lifecycle_state = static_cast<uint8_t>(usb_diag.lifecycle_state);
        }

        const bool pressed = target_stm32h723::keyPressed();
        stm32_boot::LedCode display_code = m_boot_led_code;

        if (pressed) {
            if (!prev_pressed) {
                press_start_ms = elapsed_ms;
            }
            const uint32_t held_ms = elapsed_ms - press_start_ms;
            if (held_ms >= kDfuHoldMs) {
                requestDfuAndReset();
            }
            if (held_ms >= kShortPressMaxMs) {
                display_code = stm32_boot::LedCode::DfuArming;
            }
        }
#if defined(DRIVELINK_H723_BENCH_SELFTEST)
        if (!pressed && prev_pressed && elapsed_ms - press_start_ms >= kShortPressMinMs &&
            elapsed_ms - press_start_ms < kShortPressMaxMs) {
            show_timing = !show_timing;
            display_start_ms = elapsed_ms;
        }
#endif
        prev_pressed = pressed;

#if defined(DRIVELINK_H723_BENCH_SELFTEST)
        if (show_selftest && display_code == stm32_boot::LedCode::HealthyHeartbeat) {
            target_stm32h723::ledSet(m_selftest.led(elapsed_ms - display_start_ms, show_timing));
        } else
#endif
        {
            target_stm32h723::ledSet(stm32_boot::ledStateAt(display_code, elapsed_ms));
        }
        os::beat(main_watch);
        elapsed_ms += kTickPeriodMs;
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(kTickPeriodMs));
    }

    m_time_registration.reset();
    m_link.reset();
    for (const auto watch : {main_watch, rx_watch, tx_watch, usb_watch, timer_watch}) {
        os::unwatch(watch);
    }
}

}  // namespace

int main() {
    target_stm32h723::initMpuAndCaches();
    stm32_cm7::configureFaultHandlers(target_stm32h723::mem::handoffBlock(),
                                      target_stm32h723::mem::eccFlushWord());
    if (!isPeripheralResetClean()) {
        drivelinkStm32FaultHandler(
            nullptr, static_cast<uint32_t>(stm32_boot::CrashReason::Assert), 0u);
    }
    target_stm32h723::boardIoInit();

    if (drivelink::hwcaps::findBoard(target_stm32h723::kSelectedBoard.board_id) == nullptr) {
        __asm volatile("udf #0");
    }

#if defined(DRIVELINK_H723_BENCH_FAULT)
    __asm volatile("udf #0");
#elif defined(DRIVELINK_H723_BENCH_HANG)
    for (;;) {
        __NOP();
    }
#endif
    if (!target_stm32h723::initClocks()) {
        clockFailureLoop();
    }

    const auto boot_led = bootLedCode();
    const auto rates = target_stm32h723::queryClockRates();
    if (!stm32_core_os::startClock(rates.pclk1_hz * 2)) {
        __asm volatile("udf #0");
    }

    auto& runtime = createAppRuntime(boot_led);
    if (!runtime.start()) {
        __asm volatile("udf #0");
    }

    vTaskStartScheduler();
    for (;;) {
    }
}
