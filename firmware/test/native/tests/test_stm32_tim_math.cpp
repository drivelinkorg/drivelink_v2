// The STM32 TIM driver's pure math (firmware/platforms/stm32/tim/tim_math).
#include "doctest.h"

#include <cmath>
#include <cstdint>
#include <limits>

#include "stm32_tim/tim_math.hpp"

using stm32_tim::CountExtender;
using stm32_tim::dutyToCompare;
using stm32_tim::InputFilter;
using stm32_tim::inputFilterFor;
using stm32_tim::scaleTicks;
using stm32_tim::TimeBase;
using stm32_tim::timeBaseFor;

namespace {
constexpr uint32_t kClock = 240'000'000; // the H723's timer clock
constexpr uint32_t k16 = 0xFFFF;
constexpr uint32_t k32 = 0xFFFF'FFFF;
} // namespace

TEST_CASE("stm32 tim: motor PWM frequencies need no prescaler")
{
    CHECK(timeBaseFor(kClock, 25'000, k16) == TimeBase{0, 9'599});
    CHECK(timeBaseFor(kClock, 5'000, k16) == TimeBase{0, 47'999});
    CHECK(timeBaseFor(kClock, 100'000, k16) == TimeBase{0, 2'399});
    CHECK(timeBaseFor(kClock, 25'000, k32) == TimeBase{0, 9'599});
}

TEST_CASE("stm32 tim: servo frequencies take the smallest prescaler that fits")
{
    // 240 MHz / 50 Hz = 4.8 M counts: 74 x 64,865 on a 16-bit timer.
    CHECK(timeBaseFor(kClock, 50, k16) == TimeBase{73, 64'864});
    CHECK(timeBaseFor(kClock, 333, k16) == TimeBase{10, 65'519});
    CHECK(timeBaseFor(kClock, 50, k32) == TimeBase{0, 4'799'999});
    const auto base = timeBaseFor(kClock, 50, k16);
    REQUIRE(base.has_value());
    CHECK(base->period() <= k16 + 1U);
}

TEST_CASE("stm32 tim: impossible frequencies are refused")
{
    CHECK_FALSE(timeBaseFor(kClock, 0, k16).has_value());
    CHECK_FALSE(timeBaseFor(0, 25'000, k16).has_value());
    CHECK_FALSE(timeBaseFor(kClock, kClock / 2U + 1U, k16).has_value());
    // 240 MHz / (10 Hz x 256) needs a prescale of 93,750: over 16 bits.
    CHECK_FALSE(timeBaseFor(kClock, 10, 0xFF).has_value());
    CHECK(timeBaseFor(kClock, kClock / 2U, k16) == TimeBase{0, 1});
}

TEST_CASE("stm32 tim: duty maps to a rounded, clamped compare")
{
    CHECK(dutyToCompare(0.5F, 9'600) == 4'800);
    CHECK(dutyToCompare(-0.25F, 9'600) == 2'400);
    CHECK(dutyToCompare(1.0F, 9'600) == 9'600);
    CHECK(dutyToCompare(2.0F, 9'600) == 9'600);
    CHECK(dutyToCompare(0.0F, 9'600) == 0);
    CHECK(dutyToCompare(std::numeric_limits<float>::quiet_NaN(), 9'600) == 0);
    CHECK(dutyToCompare(std::numeric_limits<float>::infinity(), 9'600) == 0);
    CHECK(dutyToCompare(1.0F / 9'600.0F, 9'600) == 1);
}

TEST_CASE("stm32 tim: servo ticks scale to the period")
{
    // Half of 14-bit full scale on a 64,865-count period, rounded half up.
    CHECK(scaleTicks(8'192, 14, 64'865) == 32'433);
    CHECK(scaleTicks(0, 14, 64'865) == 0);
    CHECK(scaleTicks(16'384, 14, 64'865) == 64'865);
    CHECK(scaleTicks(20'000, 14, 64'865) == 64'865);
    CHECK(scaleTicks(1, 0, 64'865) == 0);
    CHECK(scaleTicks(1U << 20U, 20, 4'800'000) == 4'800'000);
}

TEST_CASE("stm32 tim: the input filter is the shortest that rejects glitch_ns (multi_controller/D-156)")
{
    CHECK(inputFilterFor(kClock, 0) == InputFilter{});
    // A filter of N samples always rejects N - 1 sample periods.
    // 10 ns needs 2.4 counts: fCK_INT with N = 4 rejects 3 counts (12.5 ns).
    CHECK(inputFilterFor(kClock, 10) == InputFilter{0, 2, 12, false});
    // 1 us needs 240 counts. fDTS/32, N = 8 at CKD 0 rejects only 224; at CKD /2
    // fDTS/32, N = 5 rejects 4 x 64 = 256 counts (1.066 us).
    CHECK(inputFilterFor(kClock, 1'000) == InputFilter{1, 13, 1'066, false});
    // The longest filter (CKD /4, fDTS/32, N = 8) rejects 7 x 128 = 896 counts: 3.733 us.
    CHECK(inputFilterFor(kClock, 3'733) == InputFilter{2, 15, 3'733, false});
    CHECK(inputFilterFor(kClock, 3'734) == InputFilter{2, 15, 3'733, true});
    CHECK(inputFilterFor(kClock, 4'266) == InputFilter{2, 15, 3'733, true});
    CHECK(inputFilterFor(kClock, 10'000) == InputFilter{2, 15, 3'733, true});
}

TEST_CASE("stm32 tim: every glitch_ns gets a filter at least that long, or the cap")
{
    for (uint32_t ns = 1; ns <= 10'000; ns += 7) {
        const auto filter = inputFilterFor(kClock, ns);
        CHECK(filter.icf != 0);
        CHECK(filter.ckd <= 2);
        if (!filter.capped) {
            // applied_ns rounds down, so allow its 1 ns.
            CHECK(filter.applied_ns + 1U >= ns);
        }
    }
}

TEST_CASE("stm32 tim: a 16-bit count extends across wraps (multi_controller/D-157)")
{
    CountExtender extender;
    extender.reset(65'530);
    CHECK(extender.update(65'535) == 5);
    CHECK(extender.update(10) == 16);       // forward across the wrap
    CHECK(extender.update(65'530) == 0);    // back across it
    CHECK(extender.update(65'520) == -10);
    CHECK(extender.total() == -10);
    // 32,767 forward in one step is still read as forward.
    extender.reset(0);
    CHECK(extender.update(32'767) == 32'767);
    CHECK(extender.update(0) == 0);
}

TEST_CASE("stm32 tim: the extended total wraps like int32 without overflow")
{
    CountExtender extender;
    extender.reset(0);
    int32_t expected = 0;
    uint16_t raw = 0;
    // Forward 70,000 x 30,000 counts: past INT32_MAX.
    for (int i = 0; i < 70'000; ++i) {
        raw = static_cast<uint16_t>(raw + 30'000U);
        expected = static_cast<int32_t>(static_cast<uint32_t>(expected) + 30'000U);
        CHECK(extender.update(raw) == expected);
    }
}
