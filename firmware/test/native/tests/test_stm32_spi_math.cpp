// The STM32 H7 SPI divider: the fastest MBR setting at or below the
// requested rate, from /2 down to /256.
#include "doctest.h"

#include "stm32_spi/spi_math.hpp"

using stm32_spi::spiDivider;
using stm32_spi::validMode;

TEST_CASE("stm32 spi math: the divider rounds the rate down")
{
    CHECK(spiDivider(80'000'000, 10'000'000).mbr == 2); // /8
    CHECK(spiDivider(80'000'000, 10'000'000).hz == 10'000'000U);
    CHECK(spiDivider(80'000'000, 11'000'000).hz == 10'000'000U);
    CHECK(spiDivider(80'000'000, 9'999'999).hz == 5'000'000U);
    CHECK(spiDivider(80'000'000, 20'000'000).mbr == 1);
    CHECK(spiDivider(80'000'000, 40'000'000).mbr == 0);
    CHECK(spiDivider(80'000'000, 100'000'000).hz == 40'000'000U); // /2 is the fastest
    CHECK(spiDivider(80'000'000, 312'500).mbr == 7);              // /256
    CHECK_FALSE(spiDivider(80'000'000, 312'499).valid);
    CHECK_FALSE(spiDivider(0, 10'000'000).valid);
    CHECK_FALSE(spiDivider(80'000'000, 0).valid);
    CHECK(validMode(3));
    CHECK_FALSE(validMode(4));
}
