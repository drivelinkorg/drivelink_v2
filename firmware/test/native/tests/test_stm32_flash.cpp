#include "doctest.h"

#include "stm32_flash/geometry.hpp"

using namespace stm32_flash;

TEST_CASE("stm32_flash: H723 geometry and the app region") {
    static_assert(kH723.sector_size * kH723.sector_count == 1024u * 1024u);
    Region app{};
    REQUIRE(regionFor(kH723, 0x08020000u, 917'504u, app));
    CHECK(app.first_sector == 1u);
    CHECK(app.sector_count == 7u);
    CHECK(validRegion(kH723, app));
    CHECK(regionBytes(kH723, app) == 917'504u);
    CHECK(regionAddress(kH723, app, 0u) == 0x08020000u);
    CHECK(regionAddress(kH723, app, 0x1234u) == 0x08021234u);
    CHECK(bankSector(app, 0u) == 1u);
    CHECK(bankSector(app, 6u) == 7u);

    Region loader{};
    REQUIRE(regionFor(kH723, 0x08000000u, 131'072u, loader));
    CHECK(loader.first_sector == 0u);
    CHECK(loader.sector_count == 1u);
}

TEST_CASE("stm32_flash: regions refuse misaligned or out-of-bank spans") {
    Region r{};
    CHECK_FALSE(regionFor(kH723, 0x07FE0000u, 131'072u, r));     // before the bank
    CHECK_FALSE(regionFor(kH723, 0x08010000u, 131'072u, r));     // not sector-aligned
    CHECK_FALSE(regionFor(kH723, 0x08020000u, 100'000u, r));     // partial sector
    CHECK_FALSE(regionFor(kH723, 0x08020000u, 0u, r));
    CHECK_FALSE(regionFor(kH723, 0x08020000u, 1024u * 1024u, r)); // runs past the bank
    CHECK_FALSE(regionFor(kH723, 0x08100000u, 131'072u, r));     // after the bank
    CHECK_FALSE(validRegion(kH723, {8u, 1u}));
    CHECK_FALSE(validRegion(kH723, {1u, 0u}));
    CHECK_FALSE(validRegion(kH723, {7u, 2u}));
    CHECK(validRegion(kH723, {7u, 1u}));
}

TEST_CASE("stm32_flash: ranges and flash-word alignment") {
    const Region app{1u, 7u};
    const uint32_t end = regionBytes(kH723, app);
    CHECK(inRegion(kH723, app, 0u, end));
    CHECK(inRegion(kH723, app, end, 0u));
    CHECK_FALSE(inRegion(kH723, app, end, 1u));
    CHECK_FALSE(inRegion(kH723, app, 1u, end));
    CHECK_FALSE(inRegion(kH723, app, 0xFFFFFFF0u, 0x20u));  // no wrap-around
    CHECK(programmable(kH723, app, 0u, 32u));
    CHECK(programmable(kH723, app, end - 32u, 32u));
    CHECK_FALSE(programmable(kH723, app, 16u, 32u));
    CHECK_FALSE(programmable(kH723, app, 0u, 48u));
    CHECK_FALSE(programmable(kH723, app, end, 32u));
}
