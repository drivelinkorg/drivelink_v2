#pragma once

// Pure mapping from the loader's handoff block to the wire's reset reason and
// crash record (multi_controller/D-115, multi_controller/D-116). No CMSIS: the RCC_RSR bits are restated and
// checked against the device header in crash_report_check.cpp.

#include <cstdint>

#include "drivelink/protocol/system_diagnostics.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"

namespace stm32_core_os {

/// RCC_RSR flags (RM0468, `stm32h723xx.h`) as the loader captured them.
namespace rsr {
inline constexpr uint32_t kBor = 1u << 21;
inline constexpr uint32_t kPin = 1u << 22;
inline constexpr uint32_t kPor = 1u << 23;
inline constexpr uint32_t kSoftware = 1u << 24;
inline constexpr uint32_t kIwdg1 = 1u << 26;
inline constexpr uint32_t kWwdg1 = 1u << 28;
} // namespace rsr

/// The portable reset reasons of docs/protocol/diag.md (ESP numbering).
enum class ResetReason : uint8_t {
    Unknown = 0,
    PowerOn = 1,
    External = 2,
    Software = 3,
    Panic = 4,
    TaskWatchdog = 6,
    OtherWatchdog = 7,
    Brownout = 9,
};

/// Configurable fault status bits that make the fault address registers valid.
inline constexpr uint32_t kCfsrMmarValid = 1u << 7;
inline constexpr uint32_t kCfsrBfarValid = 1u << 15;

/// This boot's reset reason and crash record, from a validated handoff block.
/// A crash record is reported only for the boot right after it (the loader's
/// current-boot-crashed flag); any other boot reports the reset reason alone.
struct BootReport {
    ResetReason reason = ResetReason::Unknown;
    bool crashed = false; ///< this boot follows a fault or watchdog reset
    drivelink::protocol::CrashRecord record{};
    /// The loader resumed a cut install or rollback this boot (multi_controller/D-154): the
    /// fw_update::Phase (0 when nothing was resumed) and the 128 KB sector.
    uint8_t loader_resume_phase = 0;
    uint8_t loader_resume_sector = 0;
};

inline BootReport bootReportFrom(const stm32_boot::HandoffBlock& block, bool valid)
{
    namespace p = drivelink::protocol;
    BootReport out;
    const bool policy = valid && block.size >= stm32_boot::kHandoffBootPolicySize;
    const uint32_t flags = valid ? block.reset_flags : 0u;
    const bool current = policy && (block.boot_flags & stm32_boot::kBootFlagCurrentBootCrashed) != 0u;
    const bool named = current && (block.boot_flags & stm32_boot::kBootFlagNamedWatchdog) != 0u;
    stm32_boot::CrashInfo info{};
    const bool fault = current && stm32_boot::readCrash(block, info);
    const bool watchdog_record = fault && info.reason == stm32_boot::CrashReason::Watchdog;

    if ((flags & (rsr::kIwdg1 | rsr::kWwdg1)) != 0u) {
        out.reason = named ? ResetReason::TaskWatchdog : ResetReason::OtherWatchdog;
    } else if (fault && !watchdog_record) {
        out.reason = ResetReason::Panic;
    } else if ((flags & rsr::kSoftware) != 0u) {
        out.reason = ResetReason::Software;
    } else if ((flags & rsr::kPor) != 0u) {
        out.reason = ResetReason::PowerOn;
    } else if ((flags & rsr::kBor) != 0u) {
        out.reason = ResetReason::Brownout;
    } else if ((flags & rsr::kPin) != 0u) {
        out.reason = ResetReason::External;
    }
    out.crashed = current;
    if (policy) {
        const auto resume = stm32_boot::readLoaderResume(block);
        out.loader_resume_phase = resume.phase;
        out.loader_resume_sector = resume.phase != 0u ? resume.sector : 0u;
    }
    out.record.reset_reason = static_cast<uint8_t>(out.reason);
    if (!fault) {
        return out;
    }
    out.record.kind = watchdog_record ? p::CrashKind::Watchdog : p::CrashKind::Panic;
    out.record.cpu = 0;
    if (!watchdog_record) {
        out.record.pc = info.pc;
        out.record.cause = info.cfsr;
        out.record.address = (info.cfsr & kCfsrMmarValid) != 0u   ? info.mmfar
                             : (info.cfsr & kCfsrBfarValid) != 0u ? info.bfar
                                                                   : 0u;
    }
    out.record.elf_sha256 = stm32_boot::readCrashElf(block);
    if (named) {
        const auto name = stm32_boot::readWatchdogName(block);
        for (size_t i = 0; i < name.size() && i + 1 < out.record.task.size(); ++i) {
            out.record.task[i] = name[i];
        }
    }
    return out;
}

} // namespace stm32_core_os
