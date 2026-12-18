// The F411 aux target's pure parts: the clock plan's checks and the ROM DFU
// serial the console prints.

#include <array>
#include <cstdint>
#include <string_view>

#include "doctest.h"

#include "aux_f411/clock_plan.hpp"
#include "aux_f411/dfu_serial.hpp"

using aux_f411::ClockError;
using aux_f411::ClockPlan;
using aux_f411::VoltageScale;
using aux_f411::validateClockPlan;

TEST_CASE("F411 clock plan gives 96 MHz, 48 MHz USB and 3 wait states")
{
    const auto clocks = aux_f411::kClocks;
    CHECK(clocks.valid);
    CHECK(clocks.sysclk_hz == 96'000'000u);
    CHECK(clocks.hclk_hz == 96'000'000u);
    CHECK(clocks.pclk1_hz == 48'000'000u);
    CHECK(clocks.pclk2_hz == 96'000'000u);
    CHECK(clocks.apb1_tim_hz == 96'000'000u);
    CHECK(clocks.apb2_tim_hz == 96'000'000u);
    CHECK(clocks.usb_hz == 48'000'000u);
    CHECK(clocks.flash_wait_states == 3u);
}

TEST_CASE("F411 clock plan rejects plans outside the RM0383 limits")
{
    const auto error = [](auto change) {
        ClockPlan plan = aux_f411::kClockPlan;
        change(plan);
        return validateClockPlan(plan).error;
    };
    CHECK(error([](ClockPlan& p) { p.hse_hz = 27'000'000u; }) == ClockError::InvalidHse);
    CHECK(error([](ClockPlan& p) { p.hse_hz = 3'000'000u; }) == ClockError::InvalidHse);
    CHECK(error([](ClockPlan& p) { p.pll.p = 3u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.q = 16u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.m = 50u; }) == ClockError::InvalidVcoInput);
    CHECK(error([](ClockPlan& p) { p.pll.m = 24u; }) == ClockError::InvalidVcoInput);
    CHECK(error([](ClockPlan& p) { p.pll.n = 440u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.n = 90u; }) == ClockError::InvalidVcoOutput);
    CHECK(error([](ClockPlan& p) { p.hpre = 3u; }) == ClockError::InvalidDivider);
    CHECK(error([](ClockPlan& p) { p.vos = VoltageScale::Scale2; }) == ClockError::HclkExceeded);
    CHECK(error([](ClockPlan& p) { p.ppre1 = 1u; }) == ClockError::Apb1Exceeded);
    CHECK(error([](ClockPlan& p) { p.pll.q = 5u; }) == ClockError::InvalidUsbClock);
    // 100 MHz SYSCLK is in range but leaves no 48 MHz USB clock.
    CHECK(error([](ClockPlan& p) { p.pll.n = 200u; }) == ClockError::InvalidUsbClock);
}

TEST_CASE("F411 flash wait states follow HCLK")
{
    CHECK(aux_f411::detail::flashWaitStates(16'000'000u) == 0u);
    CHECK(aux_f411::detail::flashWaitStates(30'000'000u) == 0u);
    CHECK(aux_f411::detail::flashWaitStates(48'000'000u) == 1u);
    CHECK(aux_f411::detail::flashWaitStates(84'000'000u) == 2u);
    CHECK(aux_f411::detail::flashWaitStates(100'000'000u) == 3u);
}

TEST_CASE("F411 DFU serial matches the derivation bench_fw.py uses")
{
    // The H723 bench board's UID and the serial its ROM DFU reports: the
    // same derivation as tools/bench_fw.py stm32_dfu_serial().
    constexpr std::array<uint8_t, aux_f411::kUidBytes> uid{
        0x13, 0x00, 0x3B, 0x00, 0x02, 0x51, 0x35, 0x30, 0x36, 0x34, 0x38, 0x35};
    const auto serial = aux_f411::dfuSerial(uid);
    CHECK(std::string_view(serial.data()) == "357334493035");
    CHECK(serial.back() == '\0');
}
