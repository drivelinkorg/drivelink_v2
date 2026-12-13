#include "doctest.h"

#include "drivelink/fixture/self_qual.hpp"

using namespace drivelink::fixture;

TEST_CASE("fixture PWM self-qualification evaluator")
{
    constexpr uint32_t kClk = 150000000U;

    // 1 kHz @ 50% -> period 150,000 ticks, high 75,000 ticks.
    CHECK(evaluatePwmCheck(kClk, 1000, 500000, 150000, 75000, 10).pass == 1);
    // 100 kHz @ 75% -> period 1,500 ticks, high 1,125 ticks.
    CHECK(evaluatePwmCheck(kClk, 100000, 750000, 1500, 1125, 100).pass == 1);
    // Small acceptable jitter within +/-0.5% period and +/-1.5% duty.
    CHECK(evaluatePwmCheck(kClk, 100000, 750000, 1505, 1120, 100).pass == 1);

    // Unwired / zero edges fails.
    CHECK(evaluatePwmCheck(kClk, 1000, 500000, 150000, 75000, 0).pass == 0);
    CHECK(evaluatePwmCheck(kClk, 1000, 500000, 0, 0, 10).pass == 0);
    // Period off by >0.5% fails (1500 -> 1520).
    CHECK(evaluatePwmCheck(kClk, 100000, 750000, 1520, 1140, 100).pass == 0);
    // Duty off by >1.5% fails (50% -> 53%).
    CHECK(evaluatePwmCheck(kClk, 20000, 500000, 7500, 3975, 50).pass == 0);
}

TEST_CASE("fixture quadrature self-qualification evaluator")
{
    constexpr uint32_t kClk = 150000000U;

    // 1 kHz edge rate forward -> 4-state cycle = 600,000 ticks, 90 deg phase = 150,000 ticks.
    CHECK(evaluateQuadCheck(kClk, 1000, 1, 20, 600000, 150000, 1).pass == 1);
    // 50 kHz edge rate reverse -> 4-state cycle = 12,000 ticks, 90 deg phase = 3,000 ticks.
    CHECK(evaluateQuadCheck(kClk, 50000, -1, 200, 12000, 3000, -1).pass == 1);

    // Wrong direction fails.
    CHECK(evaluateQuadCheck(kClk, 50000, -1, 200, 12000, 3000, 1).pass == 0);
    // Too few edges fails.
    CHECK(evaluateQuadCheck(kClk, 1000, 1, 2, 600000, 150000, 1).pass == 0);
    // Frequency off by >1.0% fails (12,000 -> 12,250).
    CHECK(evaluateQuadCheck(kClk, 50000, -1, 200, 12250, 3062, -1).pass == 0);
    // Phase skew outside 90 +/- 15 deg fails (0.25 -> 0.35 of cycle).
    CHECK(evaluateQuadCheck(kClk, 50000, -1, 200, 12000, 4200, -1).pass == 0);
}
