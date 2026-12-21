#include "stm32_boot/boot_policy.hpp"

namespace stm32_boot {

EarlyBootAction evaluateEarlyBoot(
    HandoffBlock& block,
    bool handoff_valid,
    const ResetCause& cause,
    bool entered_without_reset) {
    if (cause.por_or_bor || !handoff_valid) {
        initEmptyHandoff(block, cause.raw_rsr);
        upgradeHandoffToBootPolicy(block);
        if (entered_without_reset) {
            block.reset_intent = static_cast<uint32_t>(ResetIntent::RomGoNormalize);
            refreshHandoffCrc(block);
            return EarlyBootAction::NormalizeReset;
        }
        return EarlyBootAction::Continue;
    }

    upgradeHandoffToBootPolicy(block);
    const bool dfu_requested = isDfuRequested(block);
    // The DFU window lasts one boot at most: only a pin reset during it counts (multi_controller/D-150).
    const bool window_reset =
        (block.boot_flags & kBootFlagDfuWindow) != 0u && isExternalPinReset(cause);
    block.boot_flags &= ~kBootFlagDfuWindow;
    block.reset_flags = cause.raw_rsr;

    if (entered_without_reset) {
        block.boot_flags &= ~kBootFlagLoaderHold;
        block.dfu_request = 0u;
        block.early_pending = 0u;
        block.early_failures = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
        block.reset_intent = static_cast<uint32_t>(ResetIntent::RomGoNormalize);
        refreshHandoffCrc(block);
        return EarlyBootAction::NormalizeReset;
    }

    if (dfu_requested || window_reset) {
        block.boot_flags &= ~kBootFlagLoaderHold;
        block.dfu_request = 0u;
        block.early_pending = 0u;
        block.early_failures = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
        block.reset_intent = static_cast<uint32_t>(ResetIntent::None);
        refreshHandoffCrc(block);
        return EarlyBootAction::EnterRomDfu;
    }

    refreshHandoffCrc(block);
    return EarlyBootAction::Continue;
}

LoaderDecision evaluateLoaderBoot(
    HandoffBlock& block,
    const ResetCause& cause,
    bool app_valid) {
    upgradeHandoffToBootPolicy(block);

    const auto intent = static_cast<ResetIntent>(block.reset_intent);
    if (!cause.watchdog_reset && intent == ResetIntent::SupervisorWatchdog &&
        block.crash_boot_seq == block.boot_seq &&
        block.crash_reason == static_cast<uint32_t>(CrashReason::Watchdog)) {
        // The published record is provisional until the loader sees IWDG1.
        clearCrash(block);
    }
    block.reset_intent = static_cast<uint32_t>(ResetIntent::None);
    block.boot_flags &= ~kBootFlagNamedWatchdog;

    if (cause.por_or_bor) {
        block.early_failures = 0u;
        block.early_pending = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
    } else if (cause.watchdog_reset) {
        block.boot_flags |= kBootFlagCurrentBootCrashed;
        if (block.early_pending != 0u && block.early_failures < kEarlyFailureLimit) {
            ++block.early_failures;
        }
        block.early_pending = 0u;
        const bool has_current_boot_record =
            (block.crash_valid == 1u) && (block.boot_seq != 0u) && (block.crash_boot_seq == block.boot_seq);
        refreshHandoffCrc(block);
        const bool named = has_current_boot_record && intent == ResetIntent::SupervisorWatchdog &&
                           readWatchdogName(block)[0] != '\0';
        if (named) {
            block.boot_flags |= kBootFlagNamedWatchdog;
        } else if (!has_current_boot_record ||
                   block.crash_reason == static_cast<uint32_t>(CrashReason::Watchdog)) {
            recordCrash(block, {.reason = CrashReason::Watchdog});
        }
    } else if (cause.software_reset && intent == ResetIntent::RomGoNormalize) {
        block.early_failures = 0u;
        block.early_pending = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
    } else if (cause.software_reset &&
               (intent == ResetIntent::IntentionalRebootClearGuard ||
                intent == ResetIntent::IntentionalRebootPreserveGuard)) {
        block.early_pending = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
        if (intent == ResetIntent::IntentionalRebootClearGuard) {
            block.early_failures = 0u;
        }
    } else if (cause.software_reset) {
        const bool current_boot_crash =
            (intent == ResetIntent::FaultReset) ||
            (block.crash_valid == 1u && block.boot_seq != 0u && block.crash_boot_seq == block.boot_seq);
        if (block.early_pending != 0u) {
            if (block.early_failures < kEarlyFailureLimit) {
                ++block.early_failures;
            }
            block.early_pending = 0u;
        }
        if (current_boot_crash) {
            block.boot_flags |= kBootFlagCurrentBootCrashed;
        } else {
            block.boot_flags &= ~kBootFlagCurrentBootCrashed;
        }
    } else {
        // Physical NRST or other non-crash hardware reset clears the failure guard
        // while preserving any historical crash record for diagnostics.
        block.early_failures = 0u;
        block.early_pending = 0u;
        block.boot_flags &= ~kBootFlagCurrentBootCrashed;
    }

    refreshHandoffCrc(block);

    const bool hold = (block.early_failures >= kEarlyFailureLimit);
    if (!hold && app_valid) {
        // The launched image publishes its own ELF SHA (setAppElf() upgrades
        // the block to v5); until then a crash records zero rather than the
        // previous image's (multi_controller/D-116).
        clearAppElf(block);
        block.boot_seq = (block.boot_seq == 0xFFFFFFFFu) ? 1u : (block.boot_seq + 1u);
        if (block.crash_boot_seq == block.boot_seq) {
            block.crash_boot_seq = 0u;
        }
        block.early_pending = 1u;
        refreshHandoffCrc(block);
        return {.launch_app = true, .hold_recovery = false, .recovery_led = LedCode::HealthyHeartbeat};
    }

    if (hold) {
        LedCode recovery_led = LedCode::CrashOther;
        CrashInfo fault{};
        if (readCrash(block, fault) && block.boot_seq != 0u && block.crash_boot_seq == block.boot_seq) {
            recovery_led = ledCodeForCrash(fault.reason);
        } else if (cause.watchdog_reset) {
            recovery_led = LedCode::CrashWatchdog;
        } else if (readCrash(block, fault)) {
            recovery_led = ledCodeForCrash(fault.reason);
        }
        refreshHandoffCrc(block);
        return {.launch_app = false, .hold_recovery = true, .recovery_led = recovery_led};
    }

    refreshHandoffCrc(block);
    return {.launch_app = false, .hold_recovery = false, .recovery_led = LedCode::LoaderNoValidApp};
}

bool beginLoaderEngine(HandoffBlock& block, const ResetCause& cause) {
    upgradeHandoffToBootPolicy(block);
    uint32_t faults = (block.boot_flags & kBootFlagEngineFaultMask) >> kBootFlagEngineFaultShift;
    const bool interrupted = (block.boot_flags & kBootFlagLoaderEngine) != 0u;
    if (!interrupted || cause.por_or_bor || !(cause.software_reset || cause.watchdog_reset)) {
        faults = 0u;
    } else if (faults < kLoaderEngineFaultLimit) {
        ++faults;
    }
    const bool run = faults < kLoaderEngineFaultLimit;
    block.boot_flags = (block.boot_flags & ~(kBootFlagLoaderEngine | kBootFlagEngineFaultMask)) |
                       (faults << kBootFlagEngineFaultShift) | (run ? kBootFlagLoaderEngine : 0u);
    refreshHandoffCrc(block);
    return run;
}

void endLoaderEngine(HandoffBlock& block) {
    upgradeHandoffToBootPolicy(block);
    block.boot_flags &= ~(kBootFlagLoaderEngine | kBootFlagEngineFaultMask);
    refreshHandoffCrc(block);
}

void setLoaderResume(HandoffBlock& block, uint8_t phase, uint8_t sector) {
    upgradeHandoffToBootPolicy(block);
    const uint32_t value = (phase & 0x7u) == 0u
                               ? 0u
                               : ((static_cast<uint32_t>(phase & 0x7u) << kBootFlagResumePhaseShift) |
                                  (static_cast<uint32_t>(sector) << kBootFlagResumeSectorShift));
    block.boot_flags = (block.boot_flags & ~(kBootFlagResumePhaseMask | kBootFlagResumeSectorMask)) | value;
    refreshHandoffCrc(block);
}

void markLoaderHold(HandoffBlock& block) {
    upgradeHandoffToBootPolicy(block);
    block.boot_flags = (block.boot_flags & ~kBootFlagDfuWindow) | kBootFlagLoaderHold;
    refreshHandoffCrc(block);
}

bool openDfuWindow(HandoffBlock& block, const ResetCause& cause) {
    upgradeHandoffToBootPolicy(block);
    const bool open = (block.boot_flags & kBootFlagLoaderHold) != 0u && isExternalPinReset(cause);
    block.boot_flags &= ~(kBootFlagLoaderHold | kBootFlagDfuWindow);
    if (open) {
        block.boot_flags |= kBootFlagDfuWindow;
    }
    refreshHandoffCrc(block);
    return open;
}

void closeDfuWindow(HandoffBlock& block) {
    upgradeHandoffToBootPolicy(block);
    block.boot_flags &= ~kBootFlagDfuWindow;
    refreshHandoffCrc(block);
}

LedCode appBootLedCode(const HandoffBlock& block) {
    if (!validateHandoff(block) || block.size < kHandoffBootPolicySize ||
        (block.boot_flags & kBootFlagCurrentBootCrashed) == 0u) {
        return LedCode::HealthyHeartbeat;
    }
    CrashInfo crash{};
    if (readCrash(block, crash)) {
        return ledCodeForCrash(crash.reason);
    }
    return LedCode::CrashOther;
}

void prepareDfuRequest(HandoffBlock& block) {
    upgradeHandoffToBootPolicy(block);
    block.early_pending = 0u;
    block.early_failures = 0u;
    block.boot_flags &= ~(kBootFlagCurrentBootCrashed | kBootFlagLoaderHold | kBootFlagDfuWindow);
    block.dfu_request = kDfuRequestMagic;
    block.reset_intent = static_cast<uint32_t>(ResetIntent::DfuRequest);
    refreshHandoffCrc(block);
}

void clearStartupGuard(HandoffBlock& block) {
    upgradeHandoffToBootPolicy(block);
    block.early_pending = 0u;
    block.early_failures = 0u;
    block.boot_flags &= ~kBootFlagCurrentBootCrashed;
    refreshHandoffCrc(block);
}

void prepareIntentionalReboot(HandoffBlock& block, bool clear_startup_guard) {
    upgradeHandoffToBootPolicy(block);
    block.early_pending = 0u;
    block.boot_flags &= ~kBootFlagCurrentBootCrashed;
    if (clear_startup_guard) {
        block.early_failures = 0u;
        block.reset_intent = static_cast<uint32_t>(ResetIntent::IntentionalRebootClearGuard);
    } else {
        block.reset_intent = static_cast<uint32_t>(ResetIntent::IntentionalRebootPreserveGuard);
    }
    refreshHandoffCrc(block);
}

void recordFaultCrash(HandoffBlock& block, const CrashInfo& info) {
    upgradeHandoffToBootPolicy(block);
    recordCrash(block, info);
    block.dfu_request = 0u;
    block.reset_intent = static_cast<uint32_t>(ResetIntent::FaultReset);
    refreshHandoffCrc(block);
}

void recordSupervisorWatchdog(HandoffBlock& block, const WatchdogName& name) {
    upgradeHandoffToNamedWatchdog(block);
    recordCrash(block, {.reason = CrashReason::Watchdog});
    if (block.version >= kHandoffNamedWatchdogVersion && block.size >= kHandoffNamedWatchdogSize) {
        for (size_t i = 0; i < name.size(); ++i) {
            block.crash_task[i / 4] |= static_cast<uint32_t>(static_cast<uint8_t>(name[i])) << (8 * (i % 4));
        }
        block.reset_intent = static_cast<uint32_t>(ResetIntent::SupervisorWatchdog);
        refreshHandoffCrc(block);
    }
}

}  // namespace stm32_boot
