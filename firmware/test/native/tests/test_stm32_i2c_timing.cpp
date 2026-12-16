// I2C v2 TIMINGR math (stm32_i2c/timing.hpp) against RM0468's timing
// formulas and the I2C-bus limits, for the H723's 120 MHz I2C kernel clock.
#include "doctest.h"

#include <cstdint>
#include <initializer_list>

#include "stm32_i2c/timing.hpp"

namespace {

using namespace stm32_i2c;

/// Each RM0468 limit, recomputed from the register fields in nanoseconds.
void checkLimits(uint32_t kernel_hz, uint32_t scl_hz, const Timing &t)
{
    const BusMode *mode = busModeFor(scl_hz);
    REQUIRE(mode != nullptr);
    REQUIRE(t.valid);
    const double clk = 1e9 / kernel_hz;
    const double tp = (t.presc + 1) * clk;

    // The fields are where TIMINGR says they are.
    CHECK(((t.timingr >> 28) & 0xFU) == t.presc);
    CHECK(((t.timingr >> 20) & 0xFU) == t.scldel);
    CHECK(((t.timingr >> 16) & 0xFU) == t.sdadel);
    CHECK(((t.timingr >> 8) & 0xFFU) == t.sclh);
    CHECK((t.timingr & 0xFFU) == t.scll);
    CHECK((t.timingr & 0x0F000000U) == 0U); // reserved bits

    // tLOW and tHIGH.
    CHECK((t.scll + 1) * tp >= mode->t_low_min_ns);
    CHECK((t.sclh + 1) * tp >= mode->t_high_min_ns);
    // Data setup: tSCLDEL >= tr + tSU;DAT.
    CHECK((t.scldel + 1) * tp >= mode->t_r_max_ns + mode->t_su_dat_min_ns);
    // Data hold: tf - tAF(min) - 3 tclk <= tSDADEL <= tVD;DAT - tr - tAF(max) - 4 tclk.
    const double sdadel = t.sdadel * tp;
    CHECK(sdadel >= mode->t_f_max_ns - static_cast<double>(kAnalogFilterMinNs) - 3 * clk);
    CHECK(sdadel + clk <=
          mode->t_vd_dat_max_ns - static_cast<double>(mode->t_r_max_ns) - kAnalogFilterMaxNs - 4 * clk);
    // Never faster than asked, even with zero rise and fall time.
    const double sync = 2 * (kAnalogFilterMinNs + 2 * clk);
    const double fastest_hz = 1e9 / ((t.scll + 1 + t.sclh + 1) * tp + sync);
    CHECK(fastest_hz <= scl_hz * 1.0001);
    CHECK(t.max_hz <= scl_hz);
    // And not needlessly slow: within 2 % of the request.
    CHECK(t.max_hz >= scl_hz * 0.98);
}

} // namespace

TEST_CASE("stm32 i2c timing: 400 kHz from the 120 MHz kernel clock meets the fast-mode limits")
{
    const Timing t = i2cTiming(120'000'000, 400'000);
    checkLimits(120'000'000, 400'000, t);
    CHECK(t.timingr == 0x30C71630U);
}

TEST_CASE("stm32 i2c timing: 100 kHz from the 120 MHz kernel clock meets the standard-mode limits")
{
    const Timing t = i2cTiming(120'000'000, 100'000);
    checkLimits(120'000'000, 100'000, t);
    CHECK(t.timingr == 0x90F3363FU);
}

TEST_CASE("stm32 i2c timing: the aux Kconfig range and other kernel clocks stay in limits")
{
    for (const uint32_t kernel : {120'000'000U, 100'000'000U, 64'000'000U}) {
        for (const uint32_t scl : {100'000U, 200'000U, 250'000U, 400'000U}) {
            CAPTURE(kernel);
            CAPTURE(scl);
            checkLimits(kernel, scl, i2cTiming(kernel, scl));
        }
    }
}

TEST_CASE("stm32 i2c timing: impossible requests are invalid")
{
    CHECK_FALSE(i2cTiming(120'000'000, 0).valid);
    CHECK_FALSE(i2cTiming(120'000'000, 1'000'001).valid);
    CHECK_FALSE(i2cTiming(0, 400'000).valid);
    CHECK_FALSE(i2cTiming(8'000'000, 400'000).valid); // kernel clock too slow for fast mode
    CHECK(busModeFor(100'000) == &kStandardMode);
    CHECK(busModeFor(100'001) == &kFastMode);
    CHECK(busModeFor(400'000) == &kFastMode);
    CHECK(busModeFor(1'000'000) == &kFastModePlus);
}
