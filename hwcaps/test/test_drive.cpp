#include "doctest.h"

#include <array>
#include <initializer_list>

#include "drivelink/hwcaps/drive.hpp"
#include "drivelink/hwcaps/registry.hpp"

using namespace drivelink::hwcaps;

namespace {

constexpr std::array kFixedLevels{DriveLevel::Low, DriveLevel::Medium, DriveLevel::High, DriveLevel::VeryHigh};
constexpr std::array kSpiFunctions{PinFunction::SpiSclk, PinFunction::SpiMosi, PinFunction::SpiMiso,
                                   PinFunction::SpiNss, PinFunction::SpiCs};
/// The output functions whose drive the clock never changes, less the open-drain GPIO.
constexpr std::array kPlainFunctions{PinFunction::GpioOut, PinFunction::MotorPwm, PinFunction::ServoPwm,
                                     PinFunction::I2cSda, PinFunction::I2cScl, PinFunction::UartTx};

/// The resolved level, or `Auto` for nullptr.
DriveLevel levelOf(const DriveLevelDesc *entry) { return entry != nullptr ? entry->level : DriveLevel::Auto; }

DriveLevel autoLevel(const Mcu &mcu, uint8_t pin, PinFunction fn, uint32_t spi_hz)
{
    return levelOf(resolveDrive(mcu, pin, fn, DriveLevel::Auto, spi_hz));
}

bool isBackupPin(uint8_t code)
{
    return code == stm32Pin('C', 13) || code == stm32Pin('C', 14) || code == stm32Pin('C', 15);
}

/// The level the firmware ran the pin at before the drive settings (pin_drive design, section 1).
DriveLevel stm32Default(uint8_t code) { return isBackupPin(code) ? DriveLevel::Low : DriveLevel::Medium; }

DriveLevel s3Default(uint8_t code)
{
    if (code == 17U || code == 18U) {
        return DriveLevel::Medium;
    }
    return code == 19U || code == 20U ? DriveLevel::VeryHigh : DriveLevel::High;
}

struct Row {
    DriveLevel level;
    uint8_t register_value, rated_mhz, load_pf, current_ma;
    bool compensation;
};

void checkTable(const Mcu &mcu, const std::array<Row, 4> &rows)
{
    REQUIRE(mcu.drive.levels.size() == rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        CAPTURE(i);
        const DriveLevelDesc *entry = findDriveLevel(mcu, rows[i].level);
        REQUIRE(entry == &mcu.drive.levels[i]);
        CHECK(entry->register_value == rows[i].register_value);
        CHECK(entry->rated_mhz == rows[i].rated_mhz);
        CHECK(entry->load_pf == rows[i].load_pf);
        CHECK(entry->current_ma == rows[i].current_ma);
        CHECK(entry->compensation == rows[i].compensation);
    }
    CHECK(findDriveLevel(mcu, DriveLevel::Auto) == nullptr);
}

/// A chip without `Medium`, with a pin limited below what a fast clock asks for and one that
/// starts above the chip's default.
constexpr std::array<PinDesc, 3> kGapPins{{{1U, "P1"}, {2U, "P2"}, {3U, "P3"}}};
constexpr std::array<DriveLevelDesc, 3> kGapLevels{{
    {DriveLevel::Low, 0U, 10U, 50U, 0U, false},
    {DriveLevel::High, 7U, 40U, 50U, 0U, false},
    {DriveLevel::VeryHigh, 9U, 80U, 50U, 0U, true},
}};
constexpr std::array<DrivePin, 2> kGapDrivePins{{
    {2U, DriveLevel::Low, DriveLevel::High},
    {3U, DriveLevel::High, DriveLevel::VeryHigh},
}};
constexpr Mcu kGapMcu{.part = "GAP",
                      .gpio_matrix = true,
                      .pins = kGapPins,
                      .drive = {kGapLevels, DriveLevel::Low, DriveLevel::VeryHigh, kGapDrivePins}};

} // namespace

TEST_CASE("hwcaps drive: the tables hold the datasheets' values")
{
    checkTable(kMcuStm32h723vgtx, {{{DriveLevel::Low, 0U, 12U, 50U, 0U, false},
                                    {DriveLevel::Medium, 1U, 60U, 50U, 0U, false},
                                    {DriveLevel::High, 2U, 85U, 50U, 0U, true},
                                    {DriveLevel::VeryHigh, 3U, 100U, 50U, 0U, true}}});
    checkTable(kMcuStm32f411ceux, {{{DriveLevel::Low, 0U, 4U, 50U, 0U, false},
                                    {DriveLevel::Medium, 1U, 25U, 50U, 0U, false},
                                    {DriveLevel::High, 2U, 50U, 40U, 0U, true},
                                    {DriveLevel::VeryHigh, 3U, 100U, 30U, 0U, true}}});
    checkTable(kMcuEsp32s3, {{{DriveLevel::Low, 0U, 0U, 0U, 5U, false},
                              {DriveLevel::Medium, 1U, 0U, 0U, 10U, false},
                              {DriveLevel::High, 2U, 0U, 0U, 20U, false},
                              {DriveLevel::VeryHigh, 3U, 0U, 0U, 40U, false}}});
}

TEST_CASE("hwcaps drive: auto keeps today's level on every STM32 pin")
{
    for (const Mcu *mcu : {&kMcuStm32h723vgtx, &kMcuStm32f411ceux}) {
        CAPTURE(mcu->part);
        for (const PinDesc &pin : mcu->pins) {
            CAPTURE(pin.name);
            // Off SPI the clock is ignored.
            for (PinFunction fn : kPlainFunctions) {
                CHECK(autoLevel(*mcu, pin.code, fn, 0U) == stm32Default(pin.code));
                CHECK(autoLevel(*mcu, pin.code, fn, UINT32_MAX) == stm32Default(pin.code));
            }
            CHECK(autoLevel(*mcu, pin.code, PinFunction::GpioOpenDrain, 0U) == DriveLevel::Low);
            CHECK(autoLevel(*mcu, pin.code, PinFunction::GpioOpenDrain, UINT32_MAX) == DriveLevel::Low);
            // On SPI, with the clock unknown and up to half medium's rating.
            for (PinFunction fn : kSpiFunctions) {
                CHECK(autoLevel(*mcu, pin.code, fn, 0U) == stm32Default(pin.code));
                CHECK(autoLevel(*mcu, pin.code, fn, 10'000'000U) == stm32Default(pin.code));
            }
        }
    }
}

TEST_CASE("hwcaps drive: auto keeps the STM32 I2C pins at medium, open drain or not")
{
    const uint8_t scl = stm32Pin('B', 10);
    const uint8_t h7_sda = stm32Pin('B', 11);
    const uint8_t f4_sda = stm32Pin('B', 3); // the F411 aux's link SDA
    CHECK(autoLevel(kMcuStm32h723vgtx, scl, PinFunction::I2cScl, 0U) == DriveLevel::Medium);
    CHECK(autoLevel(kMcuStm32h723vgtx, h7_sda, PinFunction::I2cSda, 0U) == DriveLevel::Medium);
    CHECK(autoLevel(kMcuStm32f411ceux, scl, PinFunction::I2cScl, 0U) == DriveLevel::Medium);
    CHECK(autoLevel(kMcuStm32f411ceux, f4_sda, PinFunction::I2cSda, 0U) == DriveLevel::Medium);
}

TEST_CASE("hwcaps drive: auto keeps each ESP32-S3 pin's reset level, whatever the clock")
{
    for (const PinDesc &pin : kMcuEsp32s3.pins) {
        CAPTURE(pin.name);
        for (uint32_t spi_hz : {0U, 10'000'000U, 60'000'000U, 80'000'000U, UINT32_MAX}) {
            for (PinFunction fn : kPlainFunctions) {
                CHECK(autoLevel(kMcuEsp32s3, pin.code, fn, spi_hz) == s3Default(pin.code));
            }
            for (PinFunction fn : kSpiFunctions) {
                CHECK(autoLevel(kMcuEsp32s3, pin.code, fn, spi_hz) == s3Default(pin.code));
            }
            CHECK(autoLevel(kMcuEsp32s3, pin.code, PinFunction::GpioOpenDrain, spi_hz) == s3Default(pin.code));
        }
    }
}

TEST_CASE("hwcaps drive: auto rises on SPI pins past half a level's rating")
{
    struct Step {
        uint32_t spi_hz;
        DriveLevel level;
    };
    const auto check = [](const Mcu &mcu, uint8_t pin, std::initializer_list<Step> steps) {
        CAPTURE(mcu.part);
        for (const Step &step : steps) {
            CAPTURE(step.spi_hz);
            for (PinFunction fn : kSpiFunctions) {
                CHECK(autoLevel(mcu, pin, fn, step.spi_hz) == step.level);
            }
        }
    };
    check(kMcuStm32h723vgtx, stm32Pin('B', 13),
          {{1U, DriveLevel::Medium},
           {6'000'001U, DriveLevel::Medium}, // past half of low's rating: medium is the start, not low
           {30'000'000U, DriveLevel::Medium},
           {30'000'001U, DriveLevel::High},
           {42'500'000U, DriveLevel::High},
           {42'500'001U, DriveLevel::VeryHigh},
           {50'000'000U, DriveLevel::VeryHigh},
           {50'000'001U, DriveLevel::VeryHigh}, // past the last rating
           {UINT32_MAX, DriveLevel::VeryHigh}});
    check(kMcuStm32f411ceux, stm32Pin('B', 14),
          {{1U, DriveLevel::Medium},
           {12'500'000U, DriveLevel::Medium},
           {12'500'001U, DriveLevel::High},
           {25'000'000U, DriveLevel::High},
           {25'000'001U, DriveLevel::VeryHigh},
           {50'000'001U, DriveLevel::VeryHigh},
           {UINT32_MAX, DriveLevel::VeryHigh}});
}

TEST_CASE("hwcaps drive: a fixed setting is that level, whatever the function and clock")
{
    for (const Mcu *mcu : kAllMcus) {
        CAPTURE(mcu->part);
        const uint8_t pin = 5U; // PA5, GPIO5
        CHECK(driveLimit(*mcu, pin) == DriveLevel::VeryHigh);
        for (DriveLevel setting : kFixedLevels) {
            const DriveLevelDesc *entry = findDriveLevel(*mcu, setting);
            REQUIRE(entry != nullptr);
            CHECK(resolveDrive(*mcu, pin, PinFunction::SpiSclk, setting, 60'000'000U) == entry);
            CHECK(resolveDrive(*mcu, pin, PinFunction::GpioOpenDrain, setting, 0U) == entry);
        }
    }
}

TEST_CASE("hwcaps drive: the STM32 backup-domain pins take low only")
{
    for (const Mcu *mcu : {&kMcuStm32h723vgtx, &kMcuStm32f411ceux}) {
        for (uint8_t number : {13U, 14U, 15U}) {
            const uint8_t pin = stm32Pin('C', number);
            CAPTURE(number);
            CHECK(driveLimit(*mcu, pin) == DriveLevel::Low);
            CHECK(levelOf(resolveDrive(*mcu, pin, PinFunction::GpioOut, DriveLevel::Low, 0U)) == DriveLevel::Low);
            for (DriveLevel above : {DriveLevel::Medium, DriveLevel::High, DriveLevel::VeryHigh}) {
                CHECK(resolveDrive(*mcu, pin, PinFunction::GpioOut, above, 0U) == nullptr);
            }
        }
    }
}

TEST_CASE("hwcaps drive: a chip that lacks a level refuses it, and auto steps over it")
{
    CHECK(findDriveLevel(kGapMcu, DriveLevel::Medium) == nullptr);
    CHECK(resolveDrive(kGapMcu, 1U, PinFunction::GpioOut, DriveLevel::Medium, 0U) == nullptr);
    CHECK(resolveDrive(kGapMcu, 1U, PinFunction::GpioOut, DriveLevel::High, 0U)->register_value == 7U);
    CHECK(autoLevel(kGapMcu, 1U, PinFunction::SpiSclk, 5'000'000U) == DriveLevel::Low);
    CHECK(autoLevel(kGapMcu, 1U, PinFunction::SpiSclk, 5'000'001U) == DriveLevel::High);
    CHECK(autoLevel(kGapMcu, 1U, PinFunction::SpiSclk, 20'000'001U) == DriveLevel::VeryHigh);
    // A pin that starts higher never goes below its start.
    CHECK(autoLevel(kGapMcu, 3U, PinFunction::SpiSclk, 1U) == DriveLevel::High);
}

TEST_CASE("hwcaps drive: a pin's limit caps auto and refuses a setting above it")
{
    CHECK(driveLimit(kGapMcu, 2U) == DriveLevel::High);
    CHECK(autoLevel(kGapMcu, 2U, PinFunction::SpiSclk, 5'000'000U) == DriveLevel::Low);
    // Pin 1 needs VeryHigh here; pin 2 stops at its limit instead of having no level.
    CHECK(autoLevel(kGapMcu, 1U, PinFunction::SpiSclk, 30'000'000U) == DriveLevel::VeryHigh);
    CHECK(autoLevel(kGapMcu, 2U, PinFunction::SpiSclk, 30'000'000U) == DriveLevel::High);
    CHECK(autoLevel(kGapMcu, 2U, PinFunction::SpiSclk, UINT32_MAX) == DriveLevel::High);
    // The open-drain default (VeryHigh on this chip) is capped too.
    CHECK(autoLevel(kGapMcu, 1U, PinFunction::GpioOpenDrain, 0U) == DriveLevel::VeryHigh);
    CHECK(autoLevel(kGapMcu, 2U, PinFunction::GpioOpenDrain, 0U) == DriveLevel::High);

    CHECK(resolveDrive(kGapMcu, 2U, PinFunction::SpiSclk, DriveLevel::High, 30'000'000U) != nullptr);
    CHECK(resolveDrive(kGapMcu, 2U, PinFunction::SpiSclk, DriveLevel::VeryHigh, 30'000'000U) == nullptr);
}

TEST_CASE("hwcaps drive: no level for unknown pins, values and chips")
{
    const uint8_t missing = 22U; // no GPIO22 on the S3
    CHECK(driveLimit(kMcuEsp32s3, missing) == DriveLevel::Auto);
    CHECK(resolveDrive(kMcuEsp32s3, missing, PinFunction::GpioOut, DriveLevel::Auto, 0U) == nullptr);
    CHECK(resolveDrive(kMcuEsp32s3, missing, PinFunction::GpioOut, DriveLevel::Low, 0U) == nullptr);
    CHECK(resolveDrive(kMcuEsp32s3, kNoPin, PinFunction::GpioOut, DriveLevel::Auto, 0U) == nullptr);

    // A byte from a param or the wire that names no level.
    for (uint8_t raw : {5U, 6U, 127U, 255U}) {
        CAPTURE(raw);
        const auto setting = static_cast<DriveLevel>(raw);
        CHECK(findDriveLevel(kMcuEsp32s3, setting) == nullptr);
        CHECK(resolveDrive(kMcuEsp32s3, 5U, PinFunction::GpioOut, setting, 0U) == nullptr);
    }

    constexpr Mcu bare{.part = "BARE", .pins = kGapPins};
    CHECK(driveLimit(bare, 1U) == DriveLevel::Auto);
    CHECK(resolveDrive(bare, 1U, PinFunction::GpioOut, DriveLevel::Auto, 0U) == nullptr);
    CHECK(resolveDrive(bare, 1U, PinFunction::GpioOut, DriveLevel::Low, 0U) == nullptr);
}
