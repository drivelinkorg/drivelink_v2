#include "doctest.h"

#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/led_code.hpp"
#include "stm32_boot/timer_sample.hpp"
#include "stm32_core_os/timer_queue.hpp"
#include "stm32_core_os/watchdog_supervisor.hpp"

using namespace stm32_boot;
using namespace stm32_core_os;

TEST_CASE("TIM5 deadline queue handles capacity, wrap, coalescing and cancellation")
{
    TimerQueue<2> queue;
    const auto a = queue.reserve();
    const auto b = queue.reserve();
    CHECK(queue.reserve() == kNoTimer);
    constexpr uint64_t kStart = 0xfffffff0ull;
    REQUIRE(queue.arm(a, kStart + 32, 10));
    REQUIRE(queue.arm(b, kStart + 20, 0));
    CHECK(queue.next() == kStart + 20);
    CHECK(queue.expire(b, kStart + 19) == 0);
    CHECK(queue.expire(b, kStart + 20) == 1);
    CHECK(queue.expire(b, kStart + 40) == 0);
    CHECK(queue.expire(a, kStart + 64) == 4);
    CHECK(queue.next() == kStart + 72);
    CHECK(extendedTimerUs32(0, 16, true) == kStart + 32);
    REQUIRE(queue.arm(b, kStart + 72, 10));
    CHECK(queue.expire(a, kStart + 72) == 1);
    CHECK(queue.expire(b, kStart + 72) == 1);
    queue.disarm(a);
    CHECK(queue.expire(a, kStart + 82) == 0);
    queue.release(b);
    CHECK_FALSE(queue.arm(b, kStart + 100, 0));
    CHECK(queue.reserve() == b);
    constexpr uint64_t kFarDeadline = kStart + 2 * (1ull << 32);
    REQUIRE(queue.arm(b, kFarDeadline, 0));
    CHECK(queue.expire(b, kStart + (1ull << 32)) == 0);
    CHECK(queue.next() == kFarDeadline);
    CHECK(queue.expire(b, kFarDeadline) == 1);
}

TEST_CASE("Watchdog uses registration time and rejects stale handles after slot reuse")
{
    WatchdogSupervisor<2> supervisor;
    constexpr uint64_t kStart = UINT64_MAX - 50;
    const auto first = supervisor.add("first", kStart, 100);
    const auto second = supervisor.add("second", kStart, 150);
    REQUIRE(first);
    REQUIRE(second);
    CHECK_FALSE(supervisor.add("too_many", kStart, 100));
    WatchdogName name{};
    CHECK_FALSE(supervisor.expired(48, name));
    CHECK(supervisor.expired(49, name).slot == first.slot);
    CHECK(name == WatchdogName{'f','i','r','s','t'});
    supervisor.beat(first, 50);
    supervisor.retime(second, 60, 40);
    CHECK(supervisor.expired(100, name).slot == second.slot);
    supervisor.remove(second);
    const auto replacement = supervisor.add("replacement", 100, 25);
    REQUIRE(replacement);
    CHECK(replacement.slot == second.slot);
    CHECK(replacement.generation != second.generation);
    supervisor.beat(second, 125);
    supervisor.remove(second);
    CHECK(supervisor.expired(125, name).slot == replacement.slot);
}

TEST_CASE("Named IWDG record is consumed once across loader boots")
{
    HandoffBlock block{};
    initEmptyHandoff(block, 0);
    upgradeHandoffToBootPolicy(block);
    const ResetCause watchdog{.watchdog_reset = true};
    REQUIRE(evaluateLoaderBoot(block, {}, true).launch_app);
    const WatchdogName name{'l','i','n','k','_','r','x'};
    recordSupervisorWatchdog(block, name);
    CHECK(block.version == kHandoffNamedWatchdogVersion);
    CHECK(block.size == kHandoffNamedWatchdogSize);
    CHECK(validateHandoff(block));
    auto corrupted = block;
    corrupted.crash_task[0] ^= 1;
    CHECK_FALSE(validateHandoff(corrupted));
    CHECK(readWatchdogName(block) == name);
    REQUIRE(evaluateLoaderBoot(block, watchdog, true).launch_app);
    CHECK(block.reset_intent == static_cast<uint32_t>(ResetIntent::None));
    CHECK((block.boot_flags & kBootFlagNamedWatchdog) != 0);
    CHECK(readWatchdogName(block) == name);
    REQUIRE(evaluateLoaderBoot(block, watchdog, true).launch_app);
    CHECK((block.boot_flags & kBootFlagNamedWatchdog) == 0);
    CHECK(readWatchdogName(block) == WatchdogName{});
}

TEST_CASE("A fault supersedes watchdog attribution and boot sequence wrap cannot revive it")
{
    HandoffBlock block{};
    initEmptyHandoff(block, 0);
    markStartupPending(block);
    REQUIRE(block.version == kHandoffStartupVersion);
    upgradeHandoffToBootPolicy(block);
    block.boot_seq = UINT32_MAX;
    refreshHandoffCrc(block);
    recordSupervisorWatchdog(block, WatchdogName{'m'});
    recordFaultCrash(block, {.reason = CrashReason::HardFault});
    REQUIRE(evaluateLoaderBoot(block, {.watchdog_reset = true}, true).launch_app);
    CHECK(block.boot_seq == 1);
    CHECK(readWatchdogName(block) == WatchdogName{});
    CrashInfo crash{};
    REQUIRE(readCrash(block, crash));
    CHECK(crash.reason == CrashReason::HardFault);
    CHECK((block.boot_flags & kBootFlagNamedWatchdog) == 0);
}

TEST_CASE("A retained DFU request is honored when hardware reset flags change")
{
    HandoffBlock block{};
    initEmptyHandoff(block, 0);
    upgradeHandoffToNamedWatchdog(block);
    prepareDfuRequest(block);
    const ResetCause cause{.software_reset = true, .raw_rsr = 0x1000};
    CHECK(evaluateEarlyBoot(block, true, cause, false) == EarlyBootAction::EnterRomDfu);
    CHECK(block.reset_flags == cause.raw_rsr);
    CHECK_FALSE(isDfuRequested(block));
    CHECK(validateHandoff(block));
}

TEST_CASE("Bench LED groups separate result, digits and repeat boundary")
{
    constexpr std::array<uint8_t, 2> groups{11, 2};
    CHECK(blinkCountForCode(LedCode::SelfTestPass) == 11);
    CHECK(blinkCountForCode(LedCode::SelfTestTimingFail) == 13);
    CHECK(ledGroupStateAt(groups, 0));
    CHECK_FALSE(ledGroupStateAt(groups, 3300));
    CHECK(ledGroupStateAt(groups, 4400));
    CHECK_FALSE(ledGroupStateAt(groups, 5000));
    CHECK(ledGroupStateAt(groups, 8300));
}
