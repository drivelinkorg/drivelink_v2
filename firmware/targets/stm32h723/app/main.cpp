// The H723 app's entry point. Startup order (D-114, D-117): diag, the K1
// recovery gesture (D-170), the crash counter (safe mode), littlefs and what
// it holds, the host link this boot runs (USB with its loss hook, or a UART;
// D-169), the core (CoreConfig, construct, boot, start) and its CoreLink, then
// the diag Reporter. Startup health is committed only after all of them. A
// core that fails to start is reported (core.InitFailed) and left out; the
// link, diag and the K1 DFU hold keep working.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>

#include "FreeRTOS.h"
#include "task.h"

#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"

#include "app_descriptor.hpp"
#include "board_io.hpp"
#include "core/boot.hpp"
#include "core/core.hpp"
#include "core/core_link.hpp"
#include "core/link_settings.hpp"
#include "core/registry.hpp"
#include "core_config.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/kv_store.hpp"
#include "diag.hpp"
#include "diag_reporter.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/types.hpp"
#include "platform_hooks.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"
#include "stm32_core_os/clock.hpp"
#include "stm32_core_os/core_os_stm32.hpp"
#include "stm32_core_os/crash_report.hpp"
#include "fw_update/journal.hpp"
#include "stm32_core_os/priorities.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32_core_os/watchdog.hpp"
#include "mod_imu_bno055/bus.hpp"
#include "stm32_i2c/master.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_spi/master.hpp"
#include "stm32_tim/timer.hpp"
#include "stm32_usart/usart.hpp"
#include "stoppable_task.hpp"
#include "uart_link.hpp"
#include "usb_cdc.hpp"
#include "clocks.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "mpu_config.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_boot/led_code.hpp"
#include "stm32_boot/loader_descriptor.hpp"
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

// The capture ring: its own AXI SRAM region beside the heap (D-120).
constexpr size_t kCaptureRingBytes = 64u * 1024u;
alignas(8) uint8_t g_capture_ring[kCaptureRingBytes] DRIVELINK_AXISRAM_BSS;

/// `core.InitFailed` and `core.NvsInitFailed` errors, in the littlefs
/// numbering the H723's errors use (diag::platform::errorCategory).
constexpr core_os::Err kErrInvalidArgument = -22;
constexpr core_os::Err kErrInvalidState = -1;
/// `core.NvsInitFailed` arg0, as on the S3. Never renumber.
constexpr uint32_t kNvsInitErased = 1;
constexpr uint32_t kNvsInitFailed = 2;
// OtaLoaderResumed arg0 (protocol/defs/diag_codes.yaml).
constexpr uint32_t kOtaResumedInstall = 1;
constexpr uint32_t kOtaResumedRollback = 2;

constexpr uint32_t kTickPeriodMs = 1000u / configTICK_RATE_HZ;  // 10 ms at 100 Hz.
constexpr uint32_t kShortPressMinMs = 50u;
constexpr uint32_t kShortPressMaxMs = 1500u;
constexpr uint32_t kDfuHoldMs = 2000u;

volatile uint32_t g_clock_fail_ticks_ms = 0u;

/// Read this boot's handoff: the LED code, the reset reason and crash record
/// (D-115), and publish this image's ELF SHA so a crash names it (D-116).
/// Configures core_os before anything uses it.
stm32_boot::LedCode prepareBoot() noexcept {
    namespace mem = target_stm32h723::mem;
    stm32_boot::HandoffBlock block{};
    const bool valid = stm32_cm7::readHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    if (!valid) {
        stm32_boot::initEmptyHandoff(block, 0u);
        stm32_boot::upgradeHandoffToBootPolicy(block);
    }
    const auto led = valid ? stm32_boot::appBootLedCode(block) : stm32_boot::LedCode::HealthyHeartbeat;
    const auto report = stm32_core_os::bootReportFrom(block, valid);
    drivelink::protocol::AppDescriptor descriptor;
    if (target_stm32h723::readAppDescriptor(descriptor)) {
        stm32_boot::setAppElf(block, descriptor.elf_sha256);
        stm32_core_os::setRunningImage(descriptor.elf_sha256, descriptor.version.data());
    }
    stm32_cm7::writeHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    stm32_core_os::configure({
        .crash_counter = reinterpret_cast<volatile stm32_core_os::RetainedCrashCounter*>(mem::kCrashCounterAddress),
        .boot = report,
        .version = target_stm32h723::parseFirmwareVersion(DRIVELINK_H723_VERSION),
        .capture_ring = std::span<uint8_t>(g_capture_ring),
        .reboot = &target_stm32h723::rebootThroughLoader,
    });
    return led;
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

/// Shows `code` until K1 is held for kDfuHoldMs, which requests ROM DFU and
/// resets. Runs on whatever clock is live, polling SysTick (FreeRTOS owns
/// SysTick_Handler in normal runs). With `refresh_iwdg` it keeps the IWDG the
/// loader started from resetting the board, so the code stays up.
[[noreturn]] void holdLoop(stm32_boot::LedCode code, bool refresh_iwdg) noexcept {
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
        if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0u) {
            g_clock_fail_ticks_ms = g_clock_fail_ticks_ms + 1u;
            if (refresh_iwdg) {
                IWDG1->KR = 0xAAAAu;
            }
        }
        const bool pressed = target_stm32h723::keyPressed();
        stm32_boot::LedCode active_code = code;
        if (pressed) {
            if (!prev_pressed) {
                press_start_ms = now_ms;
            }
            const uint32_t held_ms = now_ms - press_start_ms;
            if (held_ms >= kDfuHoldMs) {
                target_stm32h723::requestDfuAndReset();
            }
            if (held_ms >= kShortPressMaxMs) {
                active_code = stm32_boot::LedCode::DfuArming;
            }
        }
        prev_pressed = pressed;
        target_stm32h723::ledSet(stm32_boot::ledStateAt(active_code, now_ms));
    }
}

[[noreturn]] void clockFailureLoop() noexcept { holdLoop(stm32_boot::LedCode::ClockInitFail, false); }

/// The loader that launched this app must follow this build's boot ABI or a
/// newer one. An older loader (before the descriptor, or a lower ABI) may set
/// up the handoff, the IWDG or the reset state differently, so the app stops
/// here on LoaderTooOld, before it touches the IWDG, the clocks or the NOR.
/// No reset: an OTA trial rolls back at the next NRST; a DFU-written app
/// needs the loader rewritten (bench_fw.py h723 --erase).
void requireLoaderBootAbi() noexcept {
    stm32_boot::LoaderDescriptorBytes bytes{};
    const auto* flash = reinterpret_cast<const volatile uint8_t*>(target_stm32h723::mem::kLoaderDescriptorAddress);
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = flash[i];
    }
    if (!stm32_boot::loaderSupports(bytes, target_stm32h723::mem::kBootAbi)) {
        holdLoop(stm32_boot::LedCode::LoaderTooOld, true);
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

// Read over JTAG. Task stacks and the heap are on the link: GET_TASK_STATS
// (D-115, D-123).
struct RuntimeStats {
    uint32_t idle_stack;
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
    uint32_t uart_overruns;
    uint32_t uart_ring_overflows;
    uint32_t uart_line_errors;
};

// Application-lifetime runtime owner placed in static DTCM .bss outside the MSP
// region. FreeRTOS resets MSP to _estack on vTaskStartScheduler(), reclaiming
// main()'s startup stack for interrupts; objects referenced after scheduler start
// must never reside on main()'s stack.
class AppRuntime {
public:
    explicit AppRuntime(stm32_boot::LedCode boot_led_code) noexcept
        : m_boot_led_code(boot_led_code) {}

    AppRuntime(const AppRuntime&) = delete;
    AppRuntime& operator=(const AppRuntime&) = delete;

    bool start() noexcept {
        return m_main_task.start("h723_main", 4608, stm32_core_os::priority::kMain, [this] { run(); }) == 0;
    }

private:
    /// The USB loss hook (D-114), from the USB interrupt or service task. The
    /// lifecycle has already closed the lost connection, so no queued command
    /// of it runs; this disarms whatever armed through it. Lock-free.
    static void onUsbLoss(void* ctx, uint32_t /*lost_connection*/, stm32_usb::LossReason /*reason*/,
                          bool /*in_isr*/) {
        auto* self = static_cast<AppRuntime*>(ctx);
        core::Core* core = self->m_core.load(std::memory_order_acquire);
        if (core != nullptr && core->disarm(core::DisarmReason::Watchdog)) {
            self->m_pending_usb_losses.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void run();
    bool startCore(core::BootPlan plan);
    std::unique_ptr<drivelink::link::ByteTransport> openTransport(core::LinkBoot& link);

    stm32_boot::LedCode m_boot_led_code;
    rtos_util::StoppableTask m_main_task;
    std::unique_ptr<drivelink::link::Link> m_link;
    std::unique_ptr<core::Core> m_core_obj;
    std::unique_ptr<core::CoreLink> m_core_link;
    std::unique_ptr<diag::Reporter> m_reporter;
    std::atomic<core::Core*> m_core{nullptr};
    std::atomic<uint32_t> m_pending_usb_losses{0};
    bool m_usb_link = false; ///< this boot's host link is USB CDC
    static_assert(core_os::lockFreeAtomic<core::Core*>() && core_os::lockFreeAtomic<uint32_t>());
    volatile RuntimeStats m_stats{};
    core_os::KvInitResult m_storage_init{};
#if defined(DRIVELINK_H723_BENCH_SELFTEST)
    target_stm32h723::StorageTimingBench m_selftest;
#endif
};

/// The core's littlefs store. Static: it lives as long as the core, which is
/// never destroyed.
core_os::KvStore& kvStore() {
    static core_os::KvStore store;
    return store;
}

/// Build, boot and start the core, then its CoreLink. The loss hook is
/// already registered, so the core is published to it before CoreLink can
/// accept an ARM (D-114). Failure keeps the startup guard pending.
bool AppRuntime::startCore(core::BootPlan plan) {
    const auto types = target_stm32h723::moduleTypes();
    for (size_t i = 0; i < types.size(); ++i) {
        if (!core::descIsInTable(*types[i], drivelink::protocol::defs::kTypeTable)) {
            DIAG_ERROR(diag::codes::core::kInitFailed, kErrInvalidArgument, core::kInitStageRegistry, i);
            return false;
        }
    }
    core::BringUp up = core::bringUp(std::move(plan), target_stm32h723::coreConfig(), types);
    if (!up.status.ok()) {
        const bool registry = up.stage == core::kInitStageRegistry;
        DIAG_ERROR(diag::codes::core::kInitFailed, registry ? kErrInvalidArgument : kErrInvalidState,
                   registry ? core::kInitStageRegistry : core::kInitStageBoot,
                   registry ? up.status.index : 0u);
        return false;
    }
    if (!up.core->start().ok()) {
        DIAG_ERROR(diag::codes::core::kInitFailed, kErrInvalidState, core::kInitStageBoot, 0);
        return false;
    }
    m_core_obj = std::move(up.core);
    m_core.store(m_core_obj.get(), std::memory_order_release);
    m_core_link = std::make_unique<core::CoreLink>(*m_core_obj, *m_link);
    if (!m_core_link->isValid()) {
        m_core_link.reset();
        return false;
    }
    return true;
}

/// Open this boot's host link (D-169): a trial, else the confirmed link, else
/// the board's factory USB link, with `core.LinkReverted` for each one that
/// failed (`core::fallBackLink()`). USB starts only when it is the link, with
/// the loss hook registered before the core exists (D-114).
std::unique_ptr<drivelink::link::ByteTransport> AppRuntime::openTransport(core::LinkBoot& link) {
    for (;;) {
        const core::LinkSettings& running = link.running;
        if (!running.uart()) {
            m_usb_link = true;
            return target_stm32h723::startUsbCdc({&AppRuntime::onUsbLoss, this});
        }
        int32_t err = 0;
        auto uart = target_stm32h723::startUartLink(running.tx_pin, running.rx_pin, running.rate(), err);
        if (uart != nullptr || !core::fallBackLink(link, err)) {
            return uart;
        }
    }
}

/// K1 down at reset (D-170): let go within kShortPressMaxMs, it asks for the
/// recovery boot, a trial of the factory USB link; held to kDfuHoldMs, it is
/// the ROM DFU request as ever. Runs before anything a saved setting decides.
bool recoveryKeyAtReset(stm32_core_os::Participant main_watch) {
    if (!target_stm32h723::keyPressed()) {
        return false;
    }
    uint32_t held_ms = 0u;
    while (target_stm32h723::keyPressed()) {
        if (held_ms >= kDfuHoldMs) {
            target_stm32h723::requestDfuAndReset();
        }
        target_stm32h723::ledSet(held_ms < kShortPressMaxMs ||
                                 stm32_boot::ledStateAt(stm32_boot::LedCode::DfuArming, held_ms));
        stm32_core_os::beat(main_watch);
        vTaskDelay(1);
        held_ms += kTickPeriodMs;
    }
    target_stm32h723::ledSet(false);
    return held_ms < kShortPressMaxMs;
}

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
    // First, so that anything below can report.
    diag::init();
    const bool recovery = recoveryKeyAtReset(main_watch);
    // The loader finished an install or rollback that a reset had cut short (D-154).
    if (const auto& boot = os::bootReport(); boot.loader_resume_phase != 0u) {
        const bool rollback = boot.loader_resume_phase == static_cast<uint8_t>(fw_update::Phase::Rollback);
        DIAG_WARN(diag::codes::core::kOtaLoaderResumed, 0, rollback ? kOtaResumedRollback : kOtaResumedInstall,
                  (static_cast<uint32_t>(boot.loader_resume_phase) << 8) | boot.loader_resume_sector);
    }
    // Before anything a saved setting decides.
    const core::SafeModeDecision safe = core::countBoot();
    m_storage_init = core_os::kvInit();
    if (m_storage_init.erased) {
        DIAG_ERROR(diag::codes::core::kNvsInitFailed, m_storage_init.first_err, kNvsInitErased, 0);
    }
    if (m_storage_init.err != core_os::kOk) {
        DIAG_ERROR(diag::codes::core::kNvsInitFailed, m_storage_init.err, kNvsInitFailed, 0);
    }
    os::beat(main_watch);
    // A failed store loads the defaults: the factory USB link.
    core::BootPlan plan = core::loadBoot(kvStore(), safe, drivelink::hwcaps::kBoardWeactMiniStm32h723, recovery);
    // The BNO055 adapter checks its pins against the board and the groups
    // this boot closed, as the core checked the layout (D-165).
    mod_imu_bno055::setBusBoard(drivelink::hwcaps::kBoardWeactMiniStm32h723, plan.closed_pin_groups);
    os::beat(main_watch);
#if defined(DRIVELINK_H723_BENCH_LATE_START)
    // Complete setup after the supervisor's software deadline and while
    // IWDG is still counting. The loader should hold on the third attempt.
    vTaskDelay(pdMS_TO_TICKS(6000));
#endif
    const auto rx_watch = os::watch("link_rx", kWorkerLimitUs);
    const auto tx_watch = os::watch("link_tx", kWorkerLimitUs);
    const auto timer_watch = os::watch("timer_service", kWorkerLimitUs);
    if (!rx_watch || !tx_watch || !timer_watch) {
        __asm volatile("udf #0");
    }
    if (!os::startTimerService()) {
        __asm volatile("udf #0");
    }
    const int64_t trial_start_us = core_os::nowUs();
    auto transport = openTransport(plan.link);
    if (!transport) {
        __asm volatile("udf #0");
    }
    // A trial that no config task ends goes back to the confirmed link. Read
    // after openTransport(): a trial that failed to open is no longer one.
    const bool link_trial = plan.link.trial;
    // The USB service task is supervised only when USB is the link.
    const auto usb_watch = m_usb_link ? os::watch("usb_service", kWorkerLimitUs) : os::Participant{};
    if (m_usb_link && !usb_watch) {
        __asm volatile("udf #0");
    }
    constexpr link::Config config{
        drivelink::protocol::kMaxPayload, 8, 2,
        {"link_rx", 3072, stm32_core_os::priority::kLink},
        {"link_tx", 3072, stm32_core_os::priority::kLink},
    };
    // Constructed once on the setup task so RX/TX workspaces live in AXI SRAM
    // for the lifetime of the firmware, owned by AppRuntime outside MSP.
    m_link = std::make_unique<link::Link>(std::move(transport), config);
    if (!m_link || !m_link->isValid()) {
        __asm volatile("udf #0");
    }
    os::beat(main_watch);
    // CoreLink answers time pings; without a core there is no time service.
    const bool core_started = startCore(std::move(plan));
    os::beat(main_watch);
    // Last, so Boot carries the final instance counts. Records from above wait
    // in the diag queue and go out right after Boot.
    diag::ReporterConfig diag_cfg{};
    diag_cfg.instances_ok = m_core_obj ? static_cast<uint8_t>(m_core_obj->instanceCount()) : 0;
    diag_cfg.instances_failed = m_core_obj ? static_cast<uint8_t>(m_core_obj->instancesFailed()) : 0;
    diag_cfg.safe_mode = m_core_obj && m_core_obj->safeMode();
    m_reporter = std::make_unique<diag::Reporter>(*m_link, diag_cfg);
    stm32_core_os::cacheFixedTaskHandles();
    // An allocated task handle does not establish that its body is working.
    // Each required worker must complete a unit of work or an idle pass.
    const auto workers_started = xTaskGetTickCount();
    bool startup_healthy = false;
    link::WorkerProgress last_link{};
    uint32_t last_usb = 0;
    uint32_t last_timer = 0;
    while (core_started && m_reporter->isValid()) {
        const auto link_progress = m_link->workerProgress();
        const auto usb_progress = target_stm32h723::usbCdcStats().progress;
        const auto timer_progress = os::timerServiceProgress();
        if (link_progress.rx != last_link.rx) { os::beat(rx_watch); }
        if (link_progress.tx != last_link.tx) { os::beat(tx_watch); }
        if (usb_progress != last_usb) { os::beat(usb_watch); }
        if (timer_progress != last_timer) { os::beat(timer_watch); }
        last_link = link_progress;
        last_usb = usb_progress;
        last_timer = timer_progress;
        if (link_progress.rx != 0 && link_progress.tx != 0 && (usb_progress != 0 || !m_usb_link) &&
            timer_progress != 0 &&
            m_core_obj->workersHaveProgressed() && m_core_link->hasProgressed() && m_reporter->hasProgressed()) {
            startup_healthy = os::commitStartupHealth(&markHealthy);
            break;
        }
        // The slowest supported loop runs at 1 Hz.
        if (xTaskGetTickCount() - workers_started >= pdMS_TO_TICKS(2000)) { break; }
        vTaskDelay(1);
    }
    if (!startup_healthy) {
        // Preserve the loader's pending guard. Healthy infrastructure still
        // serves diagnostics and the recovery key in the main loop.
        DIAG_ERROR(diag::codes::core::kInitFailed, kErrInvalidState, core::kInitStageBoot, 0);
        m_boot_led_code = stm32_boot::LedCode::CrashOther;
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
        if (m_usb_link && usb_diag.progress != usb_progress) {
            os::beat(usb_watch);
        }
        if (current_timer != timer_progress) {
            os::beat(timer_watch);
        }
        link_progress = current_link;
        usb_progress = usb_diag.progress;
        timer_progress = current_timer;
        // One record per loss that disarmed an armed core (D-114).
        if (m_pending_usb_losses.load(std::memory_order_relaxed) != 0 &&
            diag::tryReport(diag::codes::core::kUsbLinkLost, 0, 0, 0)) {
            m_pending_usb_losses.fetch_sub(1, std::memory_order_relaxed);
        }
        if (elapsed_ms % 1000 == 0) {
            const auto clock_diag = stm32_core_os::clockDiagnostics();
            m_stats.idle_stack = uxTaskGetStackHighWaterMark(xTaskGetIdleTaskHandle()) * sizeof(StackType_t);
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
            const auto uart_diag = target_stm32h723::uartLinkStats();
            m_stats.uart_overruns = uart_diag.overruns;
            m_stats.uart_ring_overflows = uart_diag.ring_overflows;
            m_stats.uart_line_errors = uart_diag.line_errors;
        }
        if (core::linkTrialAbandoned(m_core_obj.get(), link_trial, trial_start_us, core_os::nowUs())) {
            core_os::reboot();
        }

        const bool pressed = target_stm32h723::keyPressed();
        stm32_boot::LedCode display_code = m_boot_led_code;
        // The recovery boot shows its trial until a host confirms it or it ends.
        if (display_code == stm32_boot::LedCode::HealthyHeartbeat && m_core_obj &&
            m_core_obj->link().recoveryTrial()) {
            display_code = stm32_boot::LedCode::LinkRecovery;
        }

        if (pressed) {
            if (!prev_pressed) {
                press_start_ms = elapsed_ms;
            }
            const uint32_t held_ms = elapsed_ms - press_start_ms;
            if (held_ms >= kDfuHoldMs) {
                target_stm32h723::requestDfuAndReset();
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

    // The core and its link are never torn down; the task stops only in tests.
    m_reporter.reset();
    m_core.store(nullptr, std::memory_order_release);
    m_core_link.reset();
    m_core_obj.reset();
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
    requireLoaderBootAbi();

    const auto* board = drivelink::hwcaps::findBoard(target_stm32h723::kSelectedBoard.board_id);
    if (board == nullptr) {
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

    const auto boot_led = prepareBoot();
    const auto rates = target_stm32h723::queryClockRates();
    if (!stm32_core_os::startClock(rates.pclk1_hz * 2)) {
        __asm volatile("udf #0");
    }
    // The pin types' timers (M10a): the plan's kernel clocks, which
    // initClocks() checked against RCC, and the board's own timers kept out.
    stm32_tim::setClocks(target_stm32h723::kClockSummary.apb1_tim_hz,
                         target_stm32h723::kClockSummary.apb2_tim_hz);
    // The bus types' kernel clocks (M11): PLL2 P and Q for SPI, PCLK1 and
    // PCLK4 for I2C; PCLK1 and PCLK2 for the UART host link (M14).
    stm32_spi::setClocks(target_stm32h723::kClockSummary.spi123_hz,
                         target_stm32h723::kClockSummary.spi45_hz);
    stm32_i2c::setClocks(target_stm32h723::kClockSummary.i2c1235_hz,
                         target_stm32h723::kClockSummary.i2c4_hz);
    stm32_usart::setClocks(target_stm32h723::kClockSummary.usart234578_hz,
                           target_stm32h723::kClockSummary.usart16910_hz);
    stm32_module_adapters::setMcu(*board->mcu);
    for (const auto& reserved : board->reserved_units) {
        if (reserved.peripheral == drivelink::hwcaps::PeripheralKind::Timer) {
            stm32_tim::reserve(reserved.unit);
        }
    }

    auto& runtime = createAppRuntime(boot_led);
    if (!runtime.start()) {
        __asm volatile("udf #0");
    }

    vTaskStartScheduler();
    for (;;) {
    }
}
