// main.cpp - DriveLink v2 entry point.
//
// Startup order: diag, the crash counter (safe mode), NVS and what it holds, the
// UART on the stored link, the core (CoreConfig from the saved settings,
// construct, boot, start) and its CoreLink, then the diag Reporter. A core that fails to start is reported
// (core.InitFailed) and left out; the link and diag keep running, so the host
// can still connect and ask what went wrong. app_main never returns.

#include <memory>
#include <utility>

#include "core/boot.hpp"
#include "core/core.hpp"
#include "core/core_config.hpp"
#include "core/core_link.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/crash_capture.hpp"
#include "core_os/kv_store.hpp"
#include "diag.hpp"
#include "diag_reporter.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "module_catalog/module_types.hpp"
#include "tick_util.hpp"
#include "uart_transport.hpp"

namespace {

/// `core.NvsInitFailed` arg0 values. Part of the diag contract
/// (protocol/defs/diag_codes.yaml): never renumber.
constexpr uint32_t kNvsInitErased = 1;
constexpr uint32_t kNvsInitFailed = 2;

/// The core's NVS store. Static: it lives as long as the core, which is
/// never destroyed.
core_os::KvStore &kvStore()
{
    static core_os::KvStore store;
    return store;
}

/// Initialise NVS. A full partition or one from a newer NVS version is
/// erased and initialised again; both that and a failure are reported. The
/// core boots either way (with the defaults when nothing could be read).
void initNvs()
{
    const core_os::KvInitResult r = core_os::kvInit();
    if (r.erased) {
        DIAG_ERROR(diag::codes::core::kNvsInitFailed, r.first_err, kNvsInitErased, 0);
    }
    if (r.err != ESP_OK) {
        DIAG_ERROR(diag::codes::core::kNvsInitFailed, r.err, kNvsInitFailed, 0);
    }
}

/// Open the UART on this boot's link: a trial, else the confirmed link, else the
/// factory one (`core.LinkReverted` for each link that failed). nullptr when none
/// opens. The S3 offers only UART, so every link here is one.
std::unique_ptr<drivelink::link::Link> openLink(core::LinkBoot &link)
{
    do {
        uart_comm::UartCommConfig cfg{};
        cfg.tx_pin = link.running.tx_pin;
        cfg.rx_pin = link.running.rx_pin;
        cfg.baud_rate = static_cast<int>(link.running.rate());
        auto uart = uart_comm::openLink(cfg);
        if (uart) {
            return uart;
        }
    } while (core::fallBackLink(link, ESP_FAIL));
    return nullptr;
}

/// A trial that no config task can end goes back to the confirmed link
/// (`core::linkTrialAbandoned()`).
void guardLinkTrial(const core::Core *core, bool trial)
{
    static const int64_t start_us = core_os::nowUs();
    if (core::linkTrialAbandoned(core, trial, start_us, core_os::nowUs())) {
        core_os::reboot();
    }
}

[[noreturn]] void idleForever(const core::Core *core = nullptr, bool trial = false)
{
    while (true) {
        vTaskDelay(rtos_util::msToTicksCeil(1000));
        guardLinkTrial(core, trial);
    }
}

} // namespace

extern "C" void app_main(void)
{
    core_os::initializeCrashCapture();
    // First, so that anything below can report.
    diag::init();

    // Before anything a saved setting decides, the link included.
    const core::SafeModeDecision safe = core::countBoot();
    initNvs();
    core::BootPlan plan = core::loadBoot(kvStore(), safe, *core::coreConfigFromKconfig().board);

    std::unique_ptr<drivelink::link::Link> uart_obj = openLink(plan.link);
    if (!uart_obj) {
        // There is no link to report on. Stay alive; the board remains reachable over JTAG or reset.
        idleForever();
    }
    drivelink::link::Link &uart = *uart_obj;
    const bool trial = plan.link.trial;

    // Core owns every protocol-facing service. The Core lives on the heap: app_main's stack is small. On
    // failure startCore() reports core.InitFailed and returns nullptr; the rest of the firmware keeps running.
    std::unique_ptr<core::Core> core_obj =
        core::startCore(std::move(plan), core::coreConfigFromKconfig(), module_catalog::kModuleTypes,
                        {.invalid_argument = ESP_ERR_INVALID_ARG, .invalid_state = ESP_ERR_INVALID_STATE});
    std::unique_ptr<core::CoreLink> core_link;
    if (core_obj) {
        core_link = std::make_unique<core::CoreLink>(*core_obj, uart);
    }

    // Last, so Boot carries the final instance counts. Records from above are
    // waiting in the diag queue and go out right after Boot.
    const core::BootSummary boot = core::bootSummary(core_obj.get());
    diag::ReporterConfig diag_cfg{};
    diag_cfg.setBoot(boot.instances_ok, boot.instances_failed, boot.safe_mode);
    diag::Reporter reporter(uart, diag_cfg);
    core_os::cacheFixedTaskHandles();

    idleForever(core_obj.get(), trial);
}
