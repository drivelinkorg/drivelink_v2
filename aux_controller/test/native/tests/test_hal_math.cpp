// The HAL value conversions to the motor and servo seams.

#include <cstdint>

#include "doctest.h"

#include "drivelink/aux_common/hal_math.hpp"

using namespace drivelink::aux_common;
namespace link = drivelink::protocol::aux_link;

TEST_CASE("hal math: servo pulses in duty ticks at 14 bits (S3 LEDC)")
{
    CHECK(servoMaxDutyTicks(14) == 16383);
    // 1500 µs at 50 Hz is 7.5 % of 16384 ticks.
    CHECK(servoDutyTicks(1500, 50, 14) == 1229);
    CHECK(servoDutyTicks(1000, 50, 14) == 819);
    CHECK(servoDutyTicks(2000, 333, 14) == 10912);
    CHECK(servoDutyTicks(0, 50, 14) == 0);
    CHECK(servoDutyTicks(20000, 50, 14) == servoMaxDutyTicks(14)); // a whole period
    CHECK(servoDutyTicks(65535, 333, 14) == servoMaxDutyTicks(14));
}

TEST_CASE("hal math: servo pulses in duty ticks at 16 bits (STM32 timers)")
{
    CHECK(servoMaxDutyTicks(16) == 65535);
    CHECK(servoDutyTicks(1500, 50, 16) == 4915);   // 7.5 % of 65536
    CHECK(servoDutyTicks(1000, 50, 16) == 3277);   // 3276.8 rounds up
    CHECK(servoDutyTicks(2000, 333, 16) == 43647); // 43646.98
    CHECK(servoDutyTicks(20000, 50, 16) == 65535);
    CHECK(servoDutyTicks(65535, 333, 16) == 65535);
}

TEST_CASE("hal math: servo pulses in duty ticks at 32 bits (STM32 TIM2 and TIM5)")
{
    CHECK(servoMaxDutyTicks(32) == 0xFFFFFFFFU);
    CHECK(servoDutyTicks(1500, 50, 32) == 322122547U);   // 7.5 % of 2^32
    CHECK(servoDutyTicks(1000, 50, 32) == 214748365U);   // 214748364.8 rounds up
    CHECK(servoDutyTicks(20000, 50, 32) == 0xFFFFFFFFU); // a whole period
    CHECK(servoDutyTicks(65535, 65535, 32) == 0xFFFFFFFFU);
    CHECK(servoDutyTicks(1500, 50, 40) == servoDutyTicks(1500, 50, 32));
}

TEST_CASE("hal math: motor magnitudes as signed seam duties")
{
    constexpr auto kFull = static_cast<uint16_t>(link::kDutyFullScale);
    CHECK(motorDuty(0, false) == 0.0f);
    CHECK(motorDuty(0, true) == 0.0f);
    CHECK(motorDuty(kFull, false) == 1.0f);
    CHECK(motorDuty(kFull, true) == -1.0f);
    CHECK(motorDuty(0xFFFF, true) == -1.0f); // clamped
    CHECK(motorDuty(16384, false) == doctest::Approx(0.5).epsilon(0.001));
}
