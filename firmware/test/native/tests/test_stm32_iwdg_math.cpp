// The IWDG timing math (firmware/platforms/stm32/iwdg/include/stm32_iwdg/iwdg_math.hpp).
#include "doctest.h"

#include "stm32_iwdg/iwdg_math.hpp"

using stm32_iwdg::settingFor;
using stm32_iwdg::timeoutUs;

TEST_CASE("stm32 iwdg: the smallest prescaler whose reload holds the timeout")
{
    // 2 s at a 47 kHz worst-case LSI (the F411's maximum): /32 counts 2938 (reload 2937).
    const auto two_s = settingFor(2'000, 47'000);
    REQUIRE(two_s.has_value());
    CHECK(two_s->prescaler == 3);
    CHECK(two_s->reload == 2'937);
    CHECK(timeoutUs(*two_s, 47'000) >= 2'000'000);
    CHECK(timeoutUs(*two_s, 47'000) < 2'002'000);
    // At the slowest LSI (17 kHz) the same setting runs longer.
    CHECK(timeoutUs(*two_s, 17'000) > 5'500'000);

    const auto short_one = settingFor(1, 32'000);
    REQUIRE(short_one.has_value());
    CHECK(short_one->prescaler == 0);
    CHECK(short_one->reload == 7);
}

TEST_CASE("stm32 iwdg: the reload fills 12 bits before the prescaler grows")
{
    // 4096 counts of /4 at 32 kHz is exactly 512 ms.
    const auto full = settingFor(512, 32'000);
    REQUIRE(full.has_value());
    CHECK(full->prescaler == 0);
    CHECK(full->reload == 0xFFF);
    const auto next = settingFor(513, 32'000);
    REQUIRE(next.has_value());
    CHECK(next->prescaler == 1);
}

TEST_CASE("stm32 iwdg: zero and too-long timeouts have no setting")
{
    CHECK_FALSE(settingFor(0, 32'000).has_value());
    CHECK_FALSE(settingFor(1'000, 0).has_value());
    // /256 x 4096 at 32 kHz is 32.768 s.
    CHECK(settingFor(32'768, 32'000).has_value());
    CHECK_FALSE(settingFor(32'769, 32'000).has_value());
}
