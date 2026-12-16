#include "doctest.h"

#include "drivelink/fixture/quad_schedule.hpp"

#include <array>
#include <vector>

using namespace drivelink::fixture;

TEST_CASE("fixture quad word encoding and timing math")
{
    constexpr uint32_t kSysClk = 150000000U;

    // 100 kHz edge rate -> 1500 cycles/state -> hold = 1497.
    const auto t = computeQuadTiming(kSysClk, 100000U, 0U, 0U, 0U);
    REQUIRE(t.valid);
    CHECK(t.state_cycles == 1500U);
    CHECK(t.actual_edge_hz == 100000U);

    const uint32_t w = encodeQuadWord(0b10U, t.state_cycles);
    CHECK((w & 0x03U) == 0b10U);
    CHECK(((w >> 2U) + 3U) == 1500U);

    // Out-of-range rates and inconsistent glitch params are rejected.
    CHECK_FALSE(computeQuadTiming(kSysClk, 0U, 0U, 0U, 0U).valid);
    CHECK_FALSE(computeQuadTiming(kSysClk, 1000001U, 0U, 0U, 0U).valid);
    CHECK_FALSE(computeQuadTiming(kSysClk, 100000U, 500U, 0U, 1U).valid);
    CHECK_FALSE(computeQuadTiming(kSysClk, 100000U, 0U, 0U, 1U).valid);
    CHECK(encodeQuadWord(0b10U, 3U) == 0b10U);
    // 500 kHz = 300 cycles/state -> 2000 ns glitch = 300 cycles cannot fit with +/-3 cycle settle.
    CHECK_FALSE(computeQuadTiming(kSysClk, 500000U, 2000U, 10U, 1U).valid);

    // 200 ns glitch at 100 kHz fits cleanly (30 cycles inside 1500 cycles).
    const auto tg = computeQuadTiming(kSysClk, 100000U, 200U, 4U, 0x01U);
    REQUIRE(tg.valid);
    CHECK(tg.glitch_cycles == 30U);
    CHECK(tg.actual_glitch_ns == 200U);
}

TEST_CASE("fixture QuadStepGenerator continuous ring, finite burst, and glitches")
{
    constexpr uint32_t kSysClk = 150000000U;

    SUBCASE("continuous forward ring emits 01 -> 11 -> 10 -> 00")
    {
        QuadStepGenerator gen;
        QuadStartRequest req{50000U, 1, 0U, 0U, 0U, 0U};
        REQUIRE(gen.configure(kSysClk, req));
        CHECK(gen.isContinuousSteady());
        std::array<uint32_t, 4> ring{};
        REQUIRE(gen.fillContinuousRing(ring));
        CHECK((ring[0] & 0x03U) == 0b01U);
        CHECK((ring[1] & 0x03U) == 0b11U);
        CHECK((ring[2] & 0x03U) == 0b10U);
        CHECK((ring[3] & 0x03U) == 0b00U);
        for (uint32_t word : ring) {
            CHECK(((word >> 2U) + 3U) == 3000U);
        }
    }

    SUBCASE("finite reverse burst with glitch preserves total state duration")
    {
        QuadStepGenerator gen;
        // 8 reverse edges @ 100 kHz (1500 cycles each), glitch 200 ns (30 cycles) on A every 4 edges.
        QuadStartRequest req{100000U, -1, 8U, 200U, 4U, 0x01U};
        REQUIRE(gen.configure(kSysClk, req));
        CHECK_FALSE(gen.isContinuousSteady());

        std::array<uint32_t, 32> words{};
        const size_t n = gen.fill(words.data(), words.size());
        CHECK(gen.isDone());
        CHECK(gen.edgesScheduled() == 8U);
        CHECK(gen.glitchesScheduled() == 2U);
        // 6 normal edges (1 word each) + 2 glitched edges (3 words each) = 12 words.
        REQUIRE(n == 12U);

        uint64_t total_cycles = 0;
        for (size_t i = 0; i < n; ++i) {
            total_cycles += (words[i] >> 2U) + 3U;
        }
        CHECK(total_cycles == 8ULL * 1500ULL);
    }

    SUBCASE("a glitch burst can finish at an exact refill boundary")
    {
        QuadStepGenerator gen;
        REQUIRE(gen.configureGlitchBurst(kSysClk, QuadGlitchRequest{0x03U, 20U, 100U, 2047U}));
        std::array<uint32_t, 2047> chunk{};
        REQUIRE(gen.fill(chunk.data(), chunk.size()) == chunk.size());
        CHECK_FALSE(gen.isDone());
        REQUIRE(gen.fill(chunk.data(), chunk.size()) == chunk.size());
        CHECK(gen.isDone());
        CHECK(chunk[0] == encodeQuadWord(0U, 15U));
        CHECK(chunk.back() == encodeQuadWord(0U, 15U));
    }

    SUBCASE("inline glitch finishes at an exact refill boundary")
    {
        QuadStepGenerator gen;
        REQUIRE(gen.configure(kSysClk, QuadStartRequest{500000U, 1, 2046U, 20U, 2046U, 1U}));
        std::array<uint32_t, 2048> chunk{};
        REQUIRE(gen.fill(chunk.data(), chunk.size()) == chunk.size());
        CHECK(gen.isDone());
        CHECK(gen.edgesScheduled() == 2046U);
        CHECK(gen.glitchesScheduled() == 1U);
    }

    SUBCASE("glitch burst timing validation")
    {
        const auto valid = computeGlitchBurstTiming(kSysClk, QuadGlitchRequest{0x01U, 400U, 5000U, 10U});
        REQUIRE(valid.valid);
        CHECK(valid.pulse_cycles == 60U);
        CHECK(valid.gap_cycles == 750U);
        CHECK(valid.actual_width_ns == 400U);

        CHECK_FALSE(computeGlitchBurstTiming(kSysClk, QuadGlitchRequest{0x00U, 400U, 5000U, 10U}).valid);
        CHECK_FALSE(computeGlitchBurstTiming(kSysClk, QuadGlitchRequest{0x01U, 10U, 5000U, 10U}).valid);
        CHECK_FALSE(computeGlitchBurstTiming(kSysClk, QuadGlitchRequest{0x01U, 400U, 5000U, 0U}).valid);

        QuadStepGenerator bgen;
        REQUIRE(bgen.configureGlitchBurst(kSysClk, QuadGlitchRequest{0x03U, 400U, 5000U, 5U}));
        std::array<uint32_t, 16> bwords{};
        const size_t bn = bgen.fill(bwords.data(), bwords.size());
        CHECK(bgen.isDone());
        CHECK(bgen.glitchesScheduled() == 5U);
        REQUIRE(bn == 10U);
        CHECK((bwords[0] & 0x03U) == 0x03U);
        CHECK((bwords[1] & 0x03U) == 0x00U);
    }

    SUBCASE("800 kHz and 1 MHz rates are valid under v4 kMaxQuadEdgeHz")
    {
        const auto t800 = computeQuadTiming(kSysClk, 800000U, 0U, 0U, 0U);
        REQUIRE(t800.valid);
        CHECK(t800.state_cycles == 188U);
        const auto t1000 = computeQuadTiming(kSysClk, 1000000U, 0U, 0U, 0U);
        REQUIRE(t1000.valid);
        CHECK(t1000.state_cycles == 150U);
        CHECK_FALSE(computeQuadTiming(kSysClk, 1000001U, 0U, 0U, 0U).valid);
    }
}
