// The H723's reset reason and crash record, from the loader's handoff block
// (multi_controller/D-115, multi_controller/D-116).

#include "doctest.h"

#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_core_os/crash_report.hpp"

#include <string_view>

namespace {

using namespace stm32_boot;
using stm32_core_os::bootReportFrom;
using stm32_core_os::ResetReason;
namespace rsr = stm32_core_os::rsr;
namespace p = drivelink::protocol;
using stm32_core_os::kCfsrBfarValid;
using stm32_core_os::kCfsrMmarValid;
constexpr uint32_t kCfsrBfar = kCfsrBfarValid | (1u << 9);
constexpr uint32_t kCfsrBoth = kCfsrBfarValid | kCfsrMmarValid;

HandoffBlock launched(uint32_t flags)
{
    HandoffBlock block{};
    initEmptyHandoff(block, flags);
    upgradeHandoffToCrashIdentity(block);
    block.boot_seq = 3u;
    refreshHandoffCrc(block);
    return block;
}

void markCurrentCrash(HandoffBlock &block)
{
    block.boot_flags |= kBootFlagCurrentBootCrashed;
    refreshHandoffCrc(block);
}

} // namespace

TEST_CASE("stm32 diagnostics: RCC_RSR maps into the portable reset reasons") {
    struct Row { uint32_t flags; ResetReason reason; };
    const Row rows[] = {
        {rsr::kPor | rsr::kBor | rsr::kPin, ResetReason::PowerOn},
        {rsr::kBor | rsr::kPin, ResetReason::Brownout},
        {rsr::kPin, ResetReason::External},
        {rsr::kSoftware | rsr::kPin, ResetReason::Software},
        {rsr::kIwdg1 | rsr::kPin, ResetReason::OtherWatchdog},
        {rsr::kWwdg1 | rsr::kPin, ResetReason::OtherWatchdog},
        {0u, ResetReason::Unknown},
    };
    for (const auto &row : rows) {
        CAPTURE(row.flags);
        const auto report = bootReportFrom(launched(row.flags), true);
        CHECK(report.reason == row.reason);
        CHECK_FALSE(report.crashed);
        CHECK(report.record.kind == p::CrashKind::Reset);
        CHECK(report.record.reset_reason == static_cast<uint8_t>(row.reason));
    }
    CHECK(bootReportFrom(launched(rsr::kPor), false).reason == ResetReason::Unknown);
}

TEST_CASE("stm32 diagnostics: a fault on the previous boot reports Panic with its registers and image") {
    auto block = launched(rsr::kSoftware | rsr::kPin);
    ElfDigest elf{};
    elf[0] = 0x5A;
    elf[31] = 0xA5;
    setAppElf(block, elf);
    recordCrash(block, {.reason = CrashReason::BusFault, .pc = 0x08031234u, .cfsr = kCfsrBfar, .bfar = 0x30000000u});
    markCurrentCrash(block);
    const auto report = bootReportFrom(block, true);
    CHECK(report.crashed);
    CHECK(report.reason == ResetReason::Panic);
    CHECK(report.record.kind == p::CrashKind::Panic);
    CHECK(report.record.cpu == 0);
    CHECK(report.record.pc == 0x08031234u);
    CHECK(report.record.cause == kCfsrBfar);
    CHECK(report.record.address == 0x30000000u);
    CHECK(report.record.elf_sha256 == elf);
    CHECK(report.record.task[0] == '\0');

    // MMFAR wins when both are valid; neither valid reports address 0.
    recordCrash(block, {.reason = CrashReason::MemManage, .cfsr = kCfsrBoth, .mmfar = 0x10u, .bfar = 0x20u});
    markCurrentCrash(block);
    CHECK(bootReportFrom(block, true).record.address == 0x10u);
    recordCrash(block, {.reason = CrashReason::UsageFault, .cfsr = 1u << 16, .mmfar = 0x10u, .bfar = 0x20u});
    markCurrentCrash(block);
    CHECK(bootReportFrom(block, true).record.address == 0u);
}

TEST_CASE("stm32 diagnostics: watchdog resets name the supervised task when the supervisor named it") {
    auto block = launched(rsr::kIwdg1 | rsr::kPin);
    recordSupervisorWatchdog(block, WatchdogName{'l', 'o', 'o', 'p', '_', '1', '0'});
    block.boot_flags |= kBootFlagNamedWatchdog;
    markCurrentCrash(block);
    auto report = bootReportFrom(block, true);
    CHECK(report.reason == ResetReason::TaskWatchdog);
    CHECK(report.record.kind == p::CrashKind::Watchdog);
    CHECK(report.record.pc == 0u);
    CHECK(std::string_view(report.record.task.data()) == "loop_10");

    // An unnamed IWDG expiry (the loader's own record) names nothing.
    auto unnamed = launched(rsr::kIwdg1 | rsr::kPin);
    recordCrash(unnamed, {.reason = CrashReason::Watchdog});
    markCurrentCrash(unnamed);
    report = bootReportFrom(unnamed, true);
    CHECK(report.reason == ResetReason::OtherWatchdog);
    CHECK(report.record.kind == p::CrashKind::Watchdog);
    CHECK(report.record.task[0] == '\0');
}

TEST_CASE("stm32 diagnostics: a crash from an earlier boot is never reported as this boot's") {
    auto block = launched(rsr::kPin);
    recordCrash(block, {.reason = CrashReason::HardFault, .pc = 0x08020000u});
    const auto report = bootReportFrom(block, true); // current-boot flag clear: historical
    CHECK_FALSE(report.crashed);
    CHECK(report.reason == ResetReason::External);
    CHECK(report.record.kind == p::CrashKind::Reset);
}

TEST_CASE("stm32 diagnostics: the boot report names the step the loader resumed (multi_controller/D-154)") {
    auto block = launched(rsr::kPor | rsr::kPin);
    CHECK(bootReportFrom(block, true).loader_resume_phase == 0u);

    setLoaderResume(block, 3u, 5u); // Program, sector 5
    auto report = bootReportFrom(block, true);
    CHECK(report.loader_resume_phase == 3u);
    CHECK(report.loader_resume_sector == 5u);
    CHECK(report.reason == ResetReason::PowerOn); // the resume bits leave the reset reason alone
    CHECK_FALSE(report.crashed);

    // Crash history and the engine bits survive the resume field and the other way round.
    markCurrentCrash(block);
    report = bootReportFrom(block, true);
    CHECK(report.crashed);
    CHECK(report.loader_resume_phase == 3u);

    // The next boot that resumed nothing clears it, and an invalid block reports nothing.
    setLoaderResume(block, 0u, 9u);
    CHECK(readLoaderResume(block).phase == 0u);
    CHECK(readLoaderResume(block).sector == 0u);
    setLoaderResume(block, 5u, 0xFFu);
    CHECK(bootReportFrom(block, true).loader_resume_sector == 0xFFu);
    CHECK(bootReportFrom(block, false).loader_resume_phase == 0u);
}
