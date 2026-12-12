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
    supervisor.remove(first, 48);
    REQUIRE(supervisor.add("healthy", 50, 500).slot == first.slot);
    supervisor.retime(second, 60, 40);
    CHECK(supervisor.expired(100, name).slot == second.slot);
    supervisor.remove(second, 99);
    const auto replacement = supervisor.add("replacement", 100, 25);
    REQUIRE(replacement);
    CHECK(replacement.slot == second.slot);
    CHECK(replacement.generation != second.generation);
    supervisor.beat(second, 125);
    supervisor.remove(second, 125);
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

TEST_CASE("Watchdog deadlines cannot be revived by a late beat or repeated retiming")
{
    WatchdogSupervisor<1> supervisor;
    const auto worker = supervisor.add("loop", 0, 100);
    supervisor.retime(worker, 50, 100);
    supervisor.retime(worker, 100, 100);
    supervisor.retime(worker, 149, 500);
    supervisor.beat(worker, 150);
    WatchdogName name{};
    CHECK(supervisor.expired(150, name).slot == worker.slot);
    supervisor.retime(worker, 151, 5'000);
    CHECK(supervisor.expired(151, name).slot == worker.slot);
    CHECK(watchdogClockAdvances(101'000, 100'000));
    CHECK_FALSE(watchdogClockAdvances(0, 100'000));
    CHECK_FALSE(watchdogClockAdvances(1'000'000, 100'000));
    WatchdogSupervisor<1> clock_check;
    using Health = WatchdogSupervisor<1>::Health;
    CHECK(clock_check.check(0, false, name) == Health::NewlyExpired);
    CHECK(name == WatchdogName{'t','i','m','5','_','c','l','o','c','k'});
    CHECK(clock_check.check(100'000, true, name) == Health::Expired);
}

TEST_CASE("A watchdog expired during startup preserves the loader's retry budget")
{
    HandoffBlock block{};
    initEmptyHandoff(block, 0);
    REQUIRE(evaluateLoaderBoot(block, {}, true).launch_app);
    for (uint32_t n = 1; n <= kEarlyFailureLimit; ++n) {
        WatchdogSupervisor<1> supervisor;
        using Health = WatchdogSupervisor<1>::Health;
        const auto main = supervisor.add("h723_main", 0, 5'000'000);
        WatchdogName name{};
        REQUIRE(supervisor.check(5'000'000, true, name) == Health::NewlyExpired);
        recordSupervisorWatchdog(block, name);
        supervisor.beat(main, 6'000'000);
        supervisor.remove(main, 6'000'000);
        if (supervisor.check(6'000'000, true, name) == Health::Healthy) {
            markStartupHealthy(block);
        }
        REQUIRE(block.early_pending == 1);
        const auto decision = evaluateLoaderBoot(block, {.watchdog_reset = true}, true);
        CHECK(block.early_failures == n);
        CHECK(decision.hold_recovery == (n == kEarlyFailureLimit));
    }
}

TEST_CASE("Watchdog slot reuse cannot hide an expiry between supervision passes")
{
    WatchdogSupervisor<1> supervisor;
    using Health = WatchdogSupervisor<1>::Health;
    WatchdogName name{};
    const auto first = supervisor.add("earlystop", 0, 100);
    REQUIRE(first);
    supervisor.remove(first, 99);
    CHECK(supervisor.check(100, true, name) == Health::Healthy);

    const auto overdue = supervisor.add("late", 100, 100);
    REQUIRE(overdue);
    supervisor.remove(overdue, 200);
    const auto replacement = supervisor.add("new", 200, 100);
    REQUIRE(replacement.slot == overdue.slot);
    CHECK(replacement.generation != overdue.generation);
    CHECK(supervisor.check(201, true, name) == Health::NewlyExpired);
    CHECK(name == WatchdogName{'l','a','t','e'});
    CHECK(supervisor.check(202, true, name) == Health::Expired);
}

TEST_CASE("Retained handoff preserves a committed boot through every torn publication")
{
    HandoffBlock initial{};
    initEmptyHandoff(initial, 0);
    REQUIRE(evaluateLoaderBoot(initial, {}, true).launch_app);
    initial.early_failures = 1;
    refreshHandoffCrc(initial);
    auto next = initial;
    recordSupervisorWatchdog(next, WatchdogName{'m'});
    struct Interrupted {};
    const auto word_count = 2 * sizeof(HandoffBlock) / sizeof(uint32_t) + 2;
    for (size_t cut = 0; cut <= word_count; ++cut) {
        CAPTURE(cut);
        auto primary = initial;
        HandoffBlock backup{};
        uint32_t marker = 0;
        size_t written = 0;
        try {
            publishHandoff(primary, backup, &marker, next,
                [&](volatile uint32_t* dst, const uint32_t* src, size_t words) {
                    for (size_t i = 0; i < words; ++i) {
                        if (written++ == cut) {
                            throw Interrupted{};
                        }
                        dst[i] = src[i];
                    }
                });
        } catch (const Interrupted&) {
        }
        HandoffBlock recovered{};
        REQUIRE(recoverHandoff(primary, backup, marker, recovered));
        CHECK(recovered.boot_seq == initial.boot_seq);
        CHECK(recovered.early_failures == initial.early_failures);
        CHECK(recovered.reset_intent == (cut == word_count ? next.reset_intent : initial.reset_intent));

        // A fault can preempt the interrupted publisher and use the valid record.
        recordFaultCrash(recovered, {.reason = CrashReason::HardFault});
        publishHandoff(primary, backup, &marker, recovered,
            [](volatile uint32_t* dst, const uint32_t* src, size_t words) {
                for (size_t i = 0; i < words; ++i) {
                    dst[i] = src[i];
                }
            });
        REQUIRE(recoverHandoff(primary, backup, marker, recovered));
        CHECK(recovered.reset_intent == static_cast<uint32_t>(ResetIntent::FaultReset));
        CHECK(recovered.early_failures == initial.early_failures);
    }
}

TEST_CASE("Named watchdog migration preserves the v1 through v3 prefixes")
{
    for (const auto version : {1u, 2u, 3u}) {
        HandoffBlock block{};
        initEmptyHandoff(block, 123);
        if (version == 2) {
            markStartupPending(block);
        } else if (version == 3) {
            REQUIRE(evaluateLoaderBoot(block, {}, true).launch_app);
        }
        REQUIRE(block.version == version);
        block.reset_flags = 123;
        block.early_failures = version >= 2 ? 2 : 0;
        refreshHandoffCrc(block);
        const auto boot_seq = block.boot_seq;
        recordSupervisorWatchdog(block, WatchdogName{'l','o','n','g'});
        REQUIRE(validateHandoff(block));
        recordSupervisorWatchdog(block, WatchdogName{'a'});
        CHECK(readWatchdogName(block) == WatchdogName{'a'});
        CHECK(block.reset_flags == 123);
        CHECK(block.early_failures == (version >= 2 ? 2 : 0));
        CHECK(block.boot_seq == boot_seq);
        block.size -= 4;
        refreshHandoffCrc(block);
        CHECK_FALSE(validateHandoff(block));
    }
}

TEST_CASE("An unrelated software reset does not turn a pending watchdog record into a crash")
{
    HandoffBlock block{};
    initEmptyHandoff(block, 0);
    REQUIRE(evaluateLoaderBoot(block, {}, true).launch_app);
    recordSupervisorWatchdog(block, WatchdogName{'l','i','n','k'});
    REQUIRE(evaluateLoaderBoot(block, {.software_reset = true}, true).launch_app);
    CHECK(block.reset_intent == static_cast<uint32_t>(ResetIntent::None));
    CHECK(readWatchdogName(block) == WatchdogName{});
    CHECK(appBootLedCode(block) == LedCode::HealthyHeartbeat);
}
