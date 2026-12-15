#pragma once

#include <cstdint>

#include "stm32_boot/handoff.hpp"
#include "stm32_boot/led_code.hpp"

namespace stm32_boot {

struct ResetCause {
    bool por_or_bor = false;
    bool pin_reset = false;
    bool software_reset = false;
    bool watchdog_reset = false;
    uint32_t raw_rsr = 0u;
};

enum class EarlyBootAction : uint8_t {
    Continue = 0,
    NormalizeReset = 1,
    EnterRomDfu = 2,
};

struct LoaderDecision {
    bool launch_app = false;
    bool hold_recovery = false;
    LedCode recovery_led = LedCode::LoaderNoValidApp;
};

/// Evaluates early loader entry before .data/.bss initialization and clocks.
/// Must remain free of mutable global/static state.
EarlyBootAction evaluateEarlyBoot(
    HandoffBlock& block,
    bool handoff_valid,
    const ResetCause& cause,
    bool entered_without_reset);

/// Evaluates startup guard, retained crash handling, and recovery hold in loader main().
LoaderDecision evaluateLoaderBoot(
    HandoffBlock& block,
    const ResetCause& cause,
    bool app_valid);

/// Clears the startup guard (attempt count, pending flag and current-boot
/// crash flag) because the loader changed the image in internal flash. Call
/// before evaluateLoaderBoot(); crash history is kept.
void clearStartupGuard(HandoffBlock& block);

/// The loader skips its update engine after this many boots in a row that a
/// fault or watchdog reset cut short while the engine ran (M9a).
inline constexpr uint32_t kLoaderEngineFaultLimit = 2u;

/// Marks the update engine as running before the loader starts it, and
/// counts the boots it was cut short by a fault or watchdog reset. Returns
/// false at kLoaderEngineFaultLimit: the loader then holds instead of running
/// it again, so a fault in the engine cannot reset forever with no LED code. A
/// power-on, pin reset or a boot where the engine finished starts the count
/// again. Write the block to SRAM4 before running the engine.
bool beginLoaderEngine(HandoffBlock& block, const ResetCause& cause);

/// Clears the running mark and the fault count once the engine returns.
void endLoaderEngine(HandoffBlock& block);

/// Returns the LED code the running application should display for the current boot.
LedCode appBootLedCode(const HandoffBlock& block);

/// Clears the startup guard and marks an explicit ROM DFU request while preserving crash history.
void prepareDfuRequest(HandoffBlock& block);

/// Marks an intentional application software reboot while preserving crash history.
void prepareIntentionalReboot(HandoffBlock& block, bool clear_startup_guard = true);

/// Records a current-boot fault crash and marks FaultReset intent before resetting.
void recordFaultCrash(HandoffBlock& block, const CrashInfo& info);
void recordSupervisorWatchdog(HandoffBlock& block, const WatchdogName& name);

}  // namespace stm32_boot
