// Every word the STM32 hand-off block's crash and early-boot steps write, and
// the limits of the clock plan and LED tables, spelled out: the loader and app
// on a board may come from different builds, so the bytes are a contract.
#include <array>
#include <cstdint>
#include <cstring>

#include "doctest.h"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/clock_plan.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_boot/led_code.hpp"

namespace {

using namespace stm32_boot;

using Words = std::array<uint32_t, sizeof(HandoffBlock) / sizeof(uint32_t)>;

// Word positions in the block.
enum Word : size_t {
    kCrc = 3,
    kDfuRequest = 4,
    kResetFlags = 5,
    kCrashValid = 6,
    kCrashReason = 7,
    kCrashPc = 8,
    kEarlyPending = 18,
    kEarlyFailures = 19,
    kBootSeq = 20,
    kCrashBootSeq = 21,
    kResetIntent = 22,
    kBootFlags = 23,
    kCrashTask = 24,
    kAppElf = 29,
    kCrashElf = 37,
};

Words wordsOf(const HandoffBlock &block)
{
    Words out{};
    std::memcpy(out.data(), &block, sizeof(block));
    return out;
}

/// A valid block of `version` whose other words all differ from each other and from 0.
HandoffBlock filledBlock(uint32_t version, uint32_t size)
{
    Words words{};
    for (size_t i = 0; i < words.size(); ++i) { words[i] = 0xA500'0000U + static_cast<uint32_t>(i); }
    HandoffBlock block{};
    std::memcpy(&block, words.data(), sizeof(block));
    block.magic = kHandoffMagic;
    block.version = version;
    block.size = size;
    refreshHandoffCrc(block);
    return block;
}

/// `expected` with the CRC the block's covered size gives.
void checkWords(const HandoffBlock &block, Words expected)
{
    HandoffBlock want{};
    std::memcpy(&want, expected.data(), sizeof(want));
    refreshHandoffCrc(want);
    expected[kCrc] = want.crc32;
    const Words actual = wordsOf(block);
    for (size_t i = 0; i < actual.size(); ++i) {
        CAPTURE(i);
        CHECK(actual[i] == expected[i]);
    }
}

struct Layout {
    uint32_t version;
    uint32_t size;
    bool boot_seq;
    bool watchdog_name;
    bool elf;
};

constexpr Layout kLayouts[] = {
    {1U, kHandoffV1Size, false, false, false},
    {2U, kHandoffStartupSize, false, false, false},
    {kHandoffBootPolicyVersion, kHandoffBootPolicySize, true, false, false},
    {kHandoffNamedWatchdogVersion, kHandoffNamedWatchdogSize, true, true, false},
    {kHandoffCrashIdentityVersion, kHandoffCrashIdentitySize, true, true, true},
};

} // namespace

TEST_CASE("stm32_boot: recording and clearing a crash writes exactly its own words in every block version")
{
    const CrashInfo info{.reason = CrashReason::BusFault, .pc = 1, .lr = 2, .psr = 3, .cfsr = 4,
                         .hfsr = 5, .mmfar = 6, .bfar = 7, .sp = 8, .extra = 9};
    for (const Layout &layout : kLayouts) {
        CAPTURE(layout.version);
        HandoffBlock block = filledBlock(layout.version, layout.size);
        REQUIRE(validateHandoff(block));
        Words expected = wordsOf(block);

        recordCrash(block, info);
        expected[kCrashValid] = 1U;
        expected[kCrashReason] = static_cast<uint32_t>(CrashReason::BusFault);
        for (uint32_t i = 0; i < 9U; ++i) { expected[kCrashPc + i] = i + 1U; }
        if (layout.boot_seq) { expected[kCrashBootSeq] = expected[kBootSeq]; }
        if (layout.watchdog_name) {
            for (size_t i = 0; i < 4U; ++i) { expected[kCrashTask + i] = 0U; }
            expected[kBootFlags] &= ~kBootFlagNamedWatchdog;
        }
        if (layout.elf) {
            for (size_t i = 0; i < 8U; ++i) { expected[kCrashElf + i] = expected[kAppElf + i]; }
        }
        checkWords(block, expected);

        clearCrash(block);
        for (size_t i = kCrashValid; i < kCrashPc + 9U; ++i) { expected[i] = 0U; }
        if (layout.boot_seq) { expected[kCrashBootSeq] = 0U; }
        if (layout.elf) {
            for (size_t i = 0; i < 8U; ++i) { expected[kCrashElf + i] = 0U; }
        }
        checkWords(block, expected);
    }
}

TEST_CASE("stm32_boot: an early boot that resets or enters ROM DFU writes exactly its own words")
{
    constexpr ResetCause kSoftware{.software_reset = true, .raw_rsr = 0x0100'0000U};
    struct Case {
        bool entered_without_reset;
        bool dfu_requested;
        EarlyBootAction action;
        ResetIntent intent;
    };
    constexpr Case kCases[] = {
        {true, false, EarlyBootAction::NormalizeReset, ResetIntent::RomGoNormalize},
        {true, true, EarlyBootAction::NormalizeReset, ResetIntent::RomGoNormalize},
        {false, true, EarlyBootAction::EnterRomDfu, ResetIntent::None},
    };
    for (const Case &c : kCases) {
        CAPTURE(c.entered_without_reset);
        CAPTURE(c.dfu_requested);
        HandoffBlock block = filledBlock(kHandoffCrashIdentityVersion, kHandoffCrashIdentitySize);
        block.boot_flags = 0xFFFF'FFFFU;
        if (c.dfu_requested) { block.dfu_request = kDfuRequestMagic; }
        refreshHandoffCrc(block);
        Words expected = wordsOf(block);

        CHECK(evaluateEarlyBoot(block, true, kSoftware, c.entered_without_reset) == c.action);
        expected[kDfuRequest] = 0U;
        expected[kResetFlags] = kSoftware.raw_rsr;
        expected[kEarlyPending] = 0U;
        expected[kEarlyFailures] = 0U;
        expected[kResetIntent] = static_cast<uint32_t>(c.intent);
        expected[kBootFlags] &= ~(kBootFlagDfuWindow | kBootFlagLoaderHold | kBootFlagCurrentBootCrashed);
        checkWords(block, expected);
    }

    // With neither, only the window flag and the reset flags change.
    HandoffBlock block = filledBlock(kHandoffCrashIdentityVersion, kHandoffCrashIdentitySize);
    block.boot_flags = 0xFFFF'FFFFU;
    refreshHandoffCrc(block);
    Words expected = wordsOf(block);
    CHECK(evaluateEarlyBoot(block, true, kSoftware, false) == EarlyBootAction::Continue);
    expected[kResetFlags] = kSoftware.raw_rsr;
    expected[kBootFlags] &= ~kBootFlagDfuWindow;
    checkWords(block, expected);
}

TEST_CASE("stm32_boot: a DFU request and an intentional reboot write exactly their own words")
{
    const auto filled = [] {
        HandoffBlock block = filledBlock(kHandoffCrashIdentityVersion, kHandoffCrashIdentitySize);
        block.boot_flags = 0xFFFF'FFFFU;
        refreshHandoffCrc(block);
        return block;
    };
    HandoffBlock block = filled();
    Words expected = wordsOf(block);
    prepareDfuRequest(block);
    expected[kDfuRequest] = kDfuRequestMagic;
    expected[kEarlyPending] = 0U;
    expected[kEarlyFailures] = 0U;
    expected[kResetIntent] = static_cast<uint32_t>(ResetIntent::DfuRequest);
    expected[kBootFlags] &= ~(kBootFlagCurrentBootCrashed | kBootFlagLoaderHold | kBootFlagDfuWindow);
    checkWords(block, expected);

    block = filled();
    expected = wordsOf(block);
    clearStartupGuard(block);
    expected[kEarlyPending] = 0U;
    expected[kEarlyFailures] = 0U;
    expected[kBootFlags] &= ~kBootFlagCurrentBootCrashed;
    checkWords(block, expected);

    block = filled();
    expected = wordsOf(block);
    prepareIntentionalReboot(block, false); // keeps the failure count
    expected[kEarlyPending] = 0U;
    expected[kResetIntent] = static_cast<uint32_t>(ResetIntent::IntentionalRebootPreserveGuard);
    expected[kBootFlags] &= ~kBootFlagCurrentBootCrashed;
    checkWords(block, expected);
}

TEST_CASE("stm32_boot: every wait-state row and clock limit holds up to its own frequency")
{
    struct Rows {
        VoltageScale vos;
        std::array<uint32_t, 4> max_mhz; ///< AXI limit of 0, 1, 2 and 3 wait states; 0 for no row
    };
    constexpr Rows kRows[] = {
        {VoltageScale::Vos0, {70, 140, 210, 275}},
        {VoltageScale::Vos1, {67, 133, 200, 0}},
        {VoltageScale::Vos2, {50, 100, 150, 0}},
        {VoltageScale::Vos3, {35, 70, 85, 0}},
    };
    for (const Rows &rows : kRows) {
        CAPTURE(static_cast<int>(rows.vos));
        CHECK_FALSE(deriveH723FlashTiming(rows.vos, 0U).valid);
        uint32_t from_hz = 1U;
        for (uint8_t ws = 0; ws < rows.max_mhz.size() && rows.max_mhz[ws] != 0U; ++ws) {
            CAPTURE(static_cast<int>(ws));
            const uint32_t to_hz = rows.max_mhz[ws] * 1'000'000U;
            for (const uint32_t hz : {from_hz, to_hz}) {
                const FlashTiming timing = deriveH723FlashTiming(rows.vos, hz);
                CHECK(timing.valid);
                CHECK(timing.wait_states == ws);
                CHECK(timing.wrhighfreq == ws);
            }
            from_hz = to_hz + 1U;
        }
        CHECK_FALSE(deriveH723FlashTiming(rows.vos, from_hz).valid);
    }
    static_assert(detail::maxAxiHz(VoltageScale::Vos0, true) == 275'000'000U);
    static_assert(detail::maxAxiHz(VoltageScale::Vos0, false) == 260'000'000U);
    static_assert(detail::maxAxiHz(VoltageScale::Vos1, false) == 200'000'000U);
    static_assert(detail::maxAxiHz(VoltageScale::Vos2, false) == 150'000'000U);
    static_assert(detail::maxAxiHz(VoltageScale::Vos3, false) == 85'000'000U);
}

TEST_CASE("stm32_boot: the clock plan reports the first PLL it refuses")
{
    H723ClockPlan plan{};
    plan.hse_hz = 25'000'000U;
    plan.pll1 = {.enabled = true, .m = 5U, .n = 96U, .p_en = true};
    const PllConfig out_of_range{.enabled = true, .m = 0U};
    const PllConfig wrong_input{.enabled = true, .m = 25U};
    plan.pll2 = out_of_range;
    plan.pll3 = wrong_input;
    CHECK(validateH723ClockPlan(plan).error == ClockError::InvalidPllConfig);
    plan.pll2 = wrong_input;
    plan.pll3 = out_of_range;
    CHECK(validateH723ClockPlan(plan).error == ClockError::InvalidPllInputRange);
    plan.pll2 = {};
    CHECK(validateH723ClockPlan(plan).error == ClockError::InvalidPllConfig);
}

TEST_CASE("stm32_boot: the steady LED patterns switch at their exact times")
{
    struct Pattern {
        LedCode code;
        uint32_t period_ms;
        uint32_t on_ms;
    };
    constexpr Pattern kPatterns[] = {
        {LedCode::HealthyHeartbeat, 1000, 120}, {LedCode::DfuArming, 100, 50},
        {LedCode::UpdateInstalling, 500, 400},  {LedCode::UpdateRollingBack, 500, 100},
        {LedCode::LinkRecovery, 500, 250},
    };
    for (const Pattern &p : kPatterns) {
        CAPTURE(static_cast<int>(p.code));
        for (uint32_t ms = 0; ms < 2U * p.period_ms; ++ms) {
            if (ledStateAt(p.code, ms) != (ms % p.period_ms < p.on_ms)) { FAIL_CHECK("wrong at ms ", ms); }
        }
    }
}
