#include "doctest.h"

#include "drivelink/fixture/self_qual.hpp"

#include <string>

using namespace drivelink::fixture;

namespace {

class FakeLoopPinOps final : public LoopPinOps {
public:
    bool pwm_enabled = true;
    bool gp0_sio_input = false;
    bool loop_rx_quiescent = true;
    bool fail_disable_pwm = false;
    bool fail_release_pins = false;
    std::string trace;
    bool quad_started = false;

    void disablePwm() override
    {
        trace += "disablePwm;";
        if (!fail_disable_pwm) {
            pwm_enabled = false;
        }
    }

    void releaseLoopPins() override
    {
        trace += "releaseLoopPins;";
        if (!fail_release_pins) {
            gp0_sio_input = true;
        }
    }

    bool isPwmSliceEnabled() const override { return pwm_enabled; }
    bool isGp0SioInput() const override { return gp0_sio_input; }
    bool isLoopRxQuiescent() const override { return loop_rx_quiescent; }
};

} // namespace

TEST_CASE("fixture PWM self-qualification evaluator (30 MHz capture ticks)")
{
    constexpr uint32_t kCapClk = 30000000U;

    // 1 kHz @ 50% -> period 30,000 ticks, high 15,000 ticks.
    CHECK(evaluatePwmCheck(kCapClk, 1000, 500000, 30000, 15000, 16).pass == 1);
    // 100 kHz @ 75% -> period 300 ticks, high 225 ticks.
    CHECK(evaluatePwmCheck(kCapClk, 100000, 750000, 300, 225, 96).pass == 1);
    // 50 Hz / 1500 us servo point -> period 600,000 ticks, high 45,000 ticks (+/- 15 ticks = +/-0.5 us).
    CHECK(evaluatePwmCheck(kCapClk, 50, 75000, 600000, 45015, 10, 15).pass == 1);
    CHECK(evaluatePwmCheck(kCapClk, 50, 75000, 600000, 45020, 10, 15).pass == 0);

    // Unwired / zero edges fails.
    CHECK(evaluatePwmCheck(kCapClk, 1000, 500000, 30000, 15000, 0).pass == 0);
    CHECK(evaluatePwmCheck(kCapClk, 1000, 500000, 0, 0, 10).pass == 0);
    // Period off by >0.5% fails (300 -> 304).
    CHECK(evaluatePwmCheck(kCapClk, 100000, 750000, 304, 228, 96).pass == 0);
    // Duty off by >1.0% fails (50% -> 51.5%).
    CHECK(evaluatePwmCheck(kCapClk, 20000, 500000, 1500, 773, 48).pass == 0);
}

TEST_CASE("fixture quadrature self-qualification evaluator (30 MHz capture ticks)")
{
    constexpr uint32_t kCapClk = 30000000U;

    // 1 kHz edge rate forward -> 4-state cycle = 120,000 ticks, 90 deg phase = 30,000 ticks.
    CHECK(evaluateQuadCheck(kCapClk, 1000, 1, 20, 120000, 30000, 1, 0).pass == 1);
    // 50 kHz edge rate reverse -> 4-state cycle = 2,400 ticks, 90 deg phase = 600 ticks.
    CHECK(evaluateQuadCheck(kCapClk, 50000, -1, 200, 2400, 600, -1, 0).pass == 1);

    // TX underruns fail even if average period looked close.
    CHECK(evaluateQuadCheck(kCapClk, 50000, -1, 200, 2400, 600, -1, 1).pass == 0);
    // Wrong direction fails.
    CHECK(evaluateQuadCheck(kCapClk, 50000, -1, 200, 2400, 600, 1, 0).pass == 0);
    // Too few edges fails.
    CHECK(evaluateQuadCheck(kCapClk, 1000, 1, 2, 120000, 30000, 1, 0).pass == 0);
    // Frequency off by >1.0% fails (2,400 -> 2,450).
    CHECK(evaluateQuadCheck(kCapClk, 50000, -1, 200, 2450, 612, -1, 0).pass == 0);
    // Phase skew outside 90 +/- 15 deg fails (0.25 -> 0.35 of cycle).
    CHECK(evaluateQuadCheck(kCapClk, 50000, -1, 200, 2400, 840, -1, 0).pass == 0);
}

TEST_CASE("fixture 10 ms XOSC-vs-capture clk_sys derivation")
{
    constexpr uint32_t kCapClk = 30000000U;
    uint32_t expected = 0;

    // 150 MHz / 5 = 30 MHz -> 10 ms (10,000 us) = 300,000 ticks.
    CHECK(evaluateClkSysCheck(kCapClk, 10000U, 300000U, expected));
    CHECK(expected == 300000U);
    CHECK(evaluateClkSysCheck(kCapClk, 10000U, 301500U, expected)); // +0.5% boundary
    CHECK_FALSE(evaluateClkSysCheck(kCapClk, 10000U, 301501U, expected));
    // Wrong sys_clk (e.g. 125 MHz -> 250,000 ticks) fails decisively.
    CHECK_FALSE(evaluateClkSysCheck(kCapClk, 10000U, 250000U, expected));
}

TEST_CASE("fixture GP0 handoff guard between PWM and quadrature")
{
    SUBCASE("happy path disables PWM, releases GP0 to SIO input, and verifies quiescence")
    {
        FakeLoopPinOps ops;
        CHECK(runGp0Handoff(ops));
        CHECK(ops.trace == "disablePwm;releaseLoopPins;");
    }

    SUBCASE("refuses quadrature if PWM slice stays enabled")
    {
        FakeLoopPinOps ops;
        ops.fail_disable_pwm = true;
        CHECK_FALSE(runGp0Handoff(ops));
    }

    SUBCASE("refuses quadrature if GP0 was not released to SIO input")
    {
        FakeLoopPinOps ops;
        ops.fail_release_pins = true;
        CHECK_FALSE(runGp0Handoff(ops));
    }

    SUBCASE("refuses quadrature if loop RX stays noisy after release")
    {
        FakeLoopPinOps ops;
        ops.loop_rx_quiescent = false;
        CHECK_FALSE(runGp0Handoff(ops));
    }
}
