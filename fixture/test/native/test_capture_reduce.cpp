#include "doctest.h"

#include "drivelink/fixture/capture_reduce.hpp"

using namespace drivelink::fixture;

TEST_CASE("fixture CaptureReducer computes period, high time, wrap, and reset")
{
    CaptureReducer red;
    red.reset(0, 0);

    // PIO X starts at 0xFFFFFFFF -> rawWordToTick31 returns 0 at X=0xFFFFFFFF.
    constexpr uint32_t kWrapBase = 0x7FFFFFFFU;
    auto mkPio = [&](uint8_t lvl, uint32_t tick31) -> uint32_t {
        const uint32_t x31 = (kWrapBase - tick31) & 0x7FFFFFFFU;
        return (static_cast<uint32_t>(lvl & 1U) << 31U) | x31;
    };

    // Cycle 1: rise @ 100, fall @ 400 (high=300), rise @ 1100 (period=1000)
    // Cycle 2: fall @ 1600 (high=500), rise @ 2100 (period=1000)
    auto e0 = red.feedPioWord(mkPio(1, 100));
    CHECK(e0.level == 1);
    CHECK(e0.tick64 == 100ULL);

    red.feedPioWord(mkPio(0, 400));
    red.feedPioWord(mkPio(1, 1100));
    red.feedPioWord(mkPio(0, 1600));
    red.feedPioWord(mkPio(1, 2100));

    const ChannelSummary s1 = red.snapshot(false);
    CHECK(s1.chan == 0);
    CHECK(s1.initial_level == 0);
    CHECK(s1.final_level == 1);
    CHECK(s1.edges == 5U);
    CHECK(s1.cycles == 2U);
    CHECK(s1.min_period_ticks == 1000U);
    CHECK(s1.max_period_ticks == 1000U);
    CHECK(s1.period_sum_ticks == 2000ULL);
    CHECK(s1.min_high_ticks == 300U);
    CHECK(s1.max_high_ticks == 500U);
    CHECK(s1.high_sum_ticks == 800ULL);

    // Reset summary preserves ongoing epoch & open high pulse, resets counters.
    const ChannelSummary s_reset = red.snapshot(true);
    CHECK(s_reset.edges == 5U);

    // Cross 31-bit wrap boundary (0x7FFFFFFF -> 0x00000064).
    const auto wrapped_fall = red.feedTick31(0, 0x7FFFFFFFU);
    CHECK(wrapped_fall.tick64 == 0x7FFFFFFFULL);
    const auto wrapped_rise = red.feedTick31(1, 50U);
    CHECK(wrapped_rise.tick64 == (1ULL << 31U) + 50ULL);
    red.addOverflow(2U);

    const ChannelSummary s2 = red.snapshot(false);
    CHECK(s2.initial_level == 1);
    CHECK(s2.final_level == 1);
    CHECK(s2.overflow_count == 2U);
    CHECK(s2.edges == 2U);
    CHECK(s2.cycles == 1U);
    CHECK(s2.min_period_ticks == static_cast<uint32_t>((1ULL << 31U) + 50ULL - 2100ULL));
    CHECK(s2.min_high_ticks == static_cast<uint32_t>(0x7FFFFFFFULL - 2100ULL));
}
