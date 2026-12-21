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

#include "stm32_flash/f4_geometry.hpp"

TEST_CASE("stm32_flash: F411 sector map, sectors of a range and program units") {
    using namespace stm32_flash::f4;
    static_assert(bankOffset(kF411, kF411.count) == 512u * 1024u);
    // aux_controller/D-25: the bootloader in sectors 0-1, its record in 2, the app in 3-7.
    Range boot{};
    Range record{};
    Range app{};
    REQUIRE(rangeFor(kF411, 0x08000000u, 32768u, boot));
    REQUIRE(rangeFor(kF411, 0x08008000u, 16384u, record));
    REQUIRE(rangeFor(kF411, 0x0800C000u, 475'136u, app));
    CHECK((boot.first == 0u && boot.count == 2u));
    CHECK((record.first == 2u && record.count == 1u));
    CHECK((app.first == 3u && app.count == 5u));
    CHECK(rangeBytes(kF411, app) == 475'136u);
    CHECK(rangeAddress(kF411, app, 0u) == 0x0800C000u);
    CHECK(rangeAddress(kF411, app, 0x4000u) == 0x08010000u);
    CHECK(bankSector(app, 0u) == 3u);
    CHECK(bankSector(app, 4u) == 7u);

    // The app range's sectors: 16, 64, 128, 128, 128 KB.
    CHECK(sectorStart(kF411, app, 0u) == 0u);
    CHECK(sectorStart(kF411, app, 1u) == 0x4000u);
    CHECK(sectorStart(kF411, app, 2u) == 0x14000u);
    CHECK(sectorBytes(kF411, app, 1u) == 65536u);
    CHECK(sectorBytes(kF411, app, 4u) == 131072u);
    CHECK(sectorBytes(kF411, app, 5u) == 0u);

    // The sector of an offset, and the sectors an image's size needs.
    CHECK(sectorAt(kF411, app, 0u) == 0u);
    CHECK(sectorAt(kF411, app, 0x3FFFu) == 0u);
    CHECK(sectorAt(kF411, app, 0x4000u) == 1u);
    CHECK(sectorAt(kF411, app, 475'135u) == 4u);
    CHECK(sectorAt(kF411, app, 475'136u) == 5u);
    CHECK(sectorsFor(kF411, app, 0u) == 0u);
    CHECK(sectorsFor(kF411, app, 1u) == 1u);
    CHECK(sectorsFor(kF411, app, 0x4000u) == 1u);
    CHECK(sectorsFor(kF411, app, 0x4001u) == 2u);
    CHECK(sectorsFor(kF411, app, 75'000u) == 2u);
    CHECK(sectorsFor(kF411, app, 475'136u) == 5u);
    CHECK(sectorsFor(kF411, app, 475'137u) == 6u); // does not fit

    // Whole words inside the range.
    CHECK(programmable(kF411, app, 0u, 4u));
    CHECK(programmable(kF411, app, 475'132u, 4u));
    CHECK_FALSE(programmable(kF411, app, 2u, 4u));
    CHECK_FALSE(programmable(kF411, app, 0u, 6u));
    CHECK_FALSE(programmable(kF411, app, 475'136u, 4u));
    CHECK(inRange(kF411, record, 16380u, 4u));
    CHECK_FALSE(inRange(kF411, record, 16384u, 4u));
}

TEST_CASE("stm32_flash: F411 ranges refuse misaligned or out-of-bank spans") {
    using namespace stm32_flash::f4;
    Range r{};
    CHECK_FALSE(rangeFor(kF411, 0x07FFC000u, 16384u, r));  // before the bank
    CHECK_FALSE(rangeFor(kF411, 0x08002000u, 16384u, r));  // not on a sector boundary
    CHECK_FALSE(rangeFor(kF411, 0x0800C000u, 20000u, r));  // partial sector
    CHECK_FALSE(rangeFor(kF411, 0x08060000u, 262144u, r)); // past the bank
    CHECK_FALSE(rangeFor(kF411, 0x08000000u, 0u, r));
    CHECK_FALSE(validRange(kF411, Range{8u, 1u}));
    CHECK_FALSE(validRange(kF411, Range{3u, 6u}));
    CHECK(validRange(kF411, Range{7u, 1u}));
}
