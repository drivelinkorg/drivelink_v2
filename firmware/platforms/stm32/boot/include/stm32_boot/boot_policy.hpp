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
    bool other_reset = false; ///< WWDG1 or a low-power (illegal Stop/Standby) reset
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

/// An NRST pulse and nothing else: RCC_RSR sets PINRSTF on every reset, so
/// the pin counts only without a power-on, software, watchdog or low-power flag.
constexpr bool isExternalPinReset(const ResetCause& cause) {
    return cause.pin_reset && !cause.por_or_bor && !cause.software_reset && !cause.watchdog_reset &&
           !cause.other_reset;
}

/// How long the loader shows the DFU arming pattern after a pin reset out of
/// a hold; a second pin reset inside it jumps to ROM DFU (M9c, multi_controller/D-150).
inline constexpr uint32_t kDfuWindowMs = 500u;

/// Marks that the loader is entering its recovery hold (no valid app, image
/// corrupt, the startup-failure hold, NOR failure). Write the block to SRAM4
/// before the hold loop.
void markLoaderHold(HandoffBlock& block);

/// Called once at the top of loader main(): clears the hold mark and returns
/// true when this boot is a pin reset out of a hold. The block then carries
/// the DFU window mark; write it to SRAM4, show the DFU arming pattern for
/// kDfuWindowMs and call closeDfuWindow(). evaluateEarlyBoot() turns a pin
/// reset inside the window into EarlyBootAction::EnterRomDfu.
bool openDfuWindow(HandoffBlock& block, const ResetCause& cause);

/// Ends the DFU window; the boot then goes on as any pin reset (a retry).
void closeDfuWindow(HandoffBlock& block);

/// Records what this boot's update engine resumed: the fw_update::Phase value
/// (0 for nothing, the low three bits kept) and the 128 KB sector (multi_controller/D-154).
void setLoaderResume(HandoffBlock& block, uint8_t phase, uint8_t sector);

struct LoaderResume {
    uint8_t phase = 0;   ///< fw_update::Phase; 0 when nothing was resumed
    uint8_t sector = 0;
};

/// What the loader resumed this boot, from a validated boot-policy block.
constexpr LoaderResume readLoaderResume(const HandoffBlock& block) {
    return {static_cast<uint8_t>((block.boot_flags & kBootFlagResumePhaseMask) >> kBootFlagResumePhaseShift),
            static_cast<uint8_t>((block.boot_flags & kBootFlagResumeSectorMask) >> kBootFlagResumeSectorShift)};
}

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
