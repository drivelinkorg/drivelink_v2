// The STM32 drivers' shared unit look-up, claim table and unit clock
// (stm32_gpio/unit_table.hpp, unit_clock.hpp) on the SPI driver's shim.
#include <array>
#include <cstdint>

#include "doctest.h"
#include "stm32_gpio/unit_clock.hpp"
#include "stm32_gpio/unit_table.hpp"

namespace {

struct Row {
    uint8_t unit;
    int tag;
};

struct Driver {};

} // namespace

TEST_CASE("stm32 units: a unit is found by its number")
{
    constexpr std::array<Row, 3> kRows{{{2, 20}, {5, 50}, {5, 51}}};
    const std::span<const Row> rows{kRows};
    REQUIRE(stm32_gpio::findUnit(rows, 2) != nullptr);
    CHECK(stm32_gpio::findUnit(rows, 2)->tag == 20);
    CHECK(stm32_gpio::findUnit(rows, 5)->tag == 50); // the first row wins
    CHECK(stm32_gpio::findUnit(rows, 3) == nullptr);
    CHECK(stm32_gpio::findUnit(std::span<const Row>{}, 2) == nullptr);
}

TEST_CASE("stm32 units: one owner per unit until it is released")
{
    stm32_gpio::UnitClaims<Driver, 7> claims;
    Driver first;
    Driver second;
    CHECK(claims.owner(3) == nullptr);
    REQUIRE(claims.claim(3, first));
    CHECK_FALSE(claims.claim(3, second));
    CHECK_FALSE(claims.claim(3, first));
    CHECK(claims.owner(3) == &first);
    REQUIRE(claims.claim(7, second)); // the last covered unit, independent of 3
    CHECK(claims.owner(7) == &second);
    claims.release(3);
    CHECK(claims.owner(3) == nullptr);
    CHECK(claims.owner(7) == &second);
    CHECK(claims.claim(3, second));
}

TEST_CASE("stm32 units: a number past the table has no owner")
{
    using Claims = stm32_gpio::UnitClaims<Driver, 7>;
    static_assert(Claims::covers(0) && Claims::covers(7) && !Claims::covers(8) && !Claims::covers(255));
    const Claims claims;
    CHECK(claims.owner(8) == nullptr);
    CHECK(claims.owner(255) == nullptr);
}

TEST_CASE("stm32 units: a claim restores the interrupt mask it found")
{
    irq_shim::state = irq_shim::State{};
    stm32_gpio::UnitClaims<Driver, 7> claims;
    Driver driver;
    REQUIRE(claims.claim(1, driver));
    CHECK(irq_shim::state.primask == 0);
    irq_shim::state.primask = 1;
    CHECK_FALSE(claims.claim(1, driver));
    CHECK(irq_shim::state.primask == 1);
    irq_shim::state = irq_shim::State{};
}

TEST_CASE("stm32 units: the unit clock changes only its own bit")
{
    uint32_t enable = 0x8000'0001U;
    uint32_t reset = 0x4000'0000U;
    const stm32_gpio::UnitClock clock{enable, reset, 14};
    clock.enableAndReset();
    CHECK(enable == 0x8000'4001U);
    CHECK(reset == 0x4000'0000U); // pulsed: set, then cleared
    clock.disable();
    CHECK(enable == 0x8000'0001U);
    CHECK(reset == 0x4000'0000U);
}
