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
