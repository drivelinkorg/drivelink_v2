#pragma once

/// Board files for the WeAct Black Pill (MiniF4x1Cx V3.1, STM32F411CEU6) used
/// as an aux, wired like DriveLink's bench (aux_controller/D-12): SPI2 on PB12-PB15, I2C2 on
/// PB10/PB3. Both boards keep both buses' pins out of the pin table, so one
/// board can be reflashed to switch (hwcaps/defs/boards/
/// weact_blackpill_f411_aux_spi.yaml and ..._aux_i2c.yaml).
///
/// - `blackpillSpi()`: SPI2 slave, NSS PB12, SCK PB13, MISO PB14, MOSI PB15
///   (AF5), hardware NSS, mode 0, node id 0 (DriveLink's first CS slot).
/// - `blackpillI2c()`: I2C2 slave, SCL PB10 (AF4), SDA PB3 (AF9), address
///   0x30 plus two straps (PB0 adds 1, PB1 adds 2): 0x30..0x33 (aux_controller/D-14), clear
///   of the S3 aux's 0x28..0x2B and the ROM bootloader's 0x39, at the
///   clock DriveLink's `bus.i2c` runs (Phase 9d).
/// - `boardFor()`: the board an image is built for (aux_controller/D-20): the CMake cache
///   variable `DRIVELINK_F411_LINK` (`spi`, `i2c`, `i2c_100khz`) picks it.
///
/// Both: the motor drivers' enable on PA10 (high enables). It floats until
/// the board IO drives it low at boot, so the motor driver board needs a
/// pull-down on it (design §6.2). Both reserve PA10, PB0 and PB1. PA15 and
/// PB4 are pulled up at reset: CONFIGURE refuses outputs on them.
///
/// Limits, from what the STM32 TIM driver serves (firmware/platforms/stm32/
/// tim/): every F411 timer runs at 96 MHz (APB1 and APB2 timer clocks,
/// `kClocks`). Motor PWM 5..100 kHz (960 counts at 100 kHz), servo 50..333 Hz
/// (a 16-bit timer with a prescaler), the encoder filter's longest glitch
/// `kMaxFilterCounts` (896) timer counts, 9333 ns at 96 MHz, and the
/// closed-loop control 125..1000 Hz from the link task's 1 kHz timer.

#include <array>
#include <cstdint>

#include "aux_f411/f411_board.hpp"
#include "drivelink/aux_common/board.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/hwcaps/types.hpp"

namespace aux_f411::blackpill {

namespace link = drivelink::protocol::aux_link;
namespace hw = drivelink::hwcaps;

inline constexpr drivelink::aux_common::Limits kLimits{5000, 100000, 50, 333, 9333, 125, 1000};

inline constexpr uint8_t kDriverEnablePin = hw::stm32Pin('A', 10);
/// NSS, SCK, MISO, MOSI.
inline constexpr std::array<uint8_t, 4> kSpiPins{hw::stm32Pin('B', 12), hw::stm32Pin('B', 13),
                                                 hw::stm32Pin('B', 14), hw::stm32Pin('B', 15)};
inline constexpr uint8_t kSpiAf = 5;
inline constexpr uint8_t kSpiUnit = 2;
/// SCL, SDA.
inline constexpr std::array<uint8_t, 2> kI2cPins{hw::stm32Pin('B', 10), hw::stm32Pin('B', 3)};
inline constexpr uint8_t kI2cSclAf = 4;
inline constexpr uint8_t kI2cSdaAf = 9;
inline constexpr uint8_t kI2cUnit = 2;
inline constexpr std::array<uint8_t, 2> kI2cStraps{hw::stm32Pin('B', 0), hw::stm32Pin('B', 1)};
inline constexpr uint8_t kI2cAddressBase = 0x30;
/// The STM32 ROM bootloader's I2C address (AN2606): no strap setting may
/// reach it.
inline constexpr uint8_t kRomBootloaderI2cAddress = 0x39;
inline constexpr uint32_t kI2cDefaultClockHz = 400000;
/// The `i2c_100khz` image's clock (as the S3 aux's image of that name).
inline constexpr uint32_t kI2cSlowClockHz = 100000;

inline drivelink::aux_common::Board baseBoard()
{
    drivelink::aux_common::Board b;
    b.driver_enable_pin = kDriverEnablePin;
    b.max_channels = static_cast<uint8_t>(link::kMaxChannels);
    b.limits = kLimits;
    return b;
}

inline F411Board blackpillSpi()
{
    F411Board s;
    s.name = "blackpill-spi";
    s.board = baseBoard();
    s.board.hardware = &hw::kBoardWeactBlackpillF411AuxSpi;
    s.board.transport = link::Transport::Spi;
    s.board.node_id_base = 0;
    s.board.transport_pins = kSpiPins;
    s.spi = {kSpiPins[0], kSpiPins[1], kSpiPins[2], kSpiPins[3], kSpiAf, kSpiUnit, 0};
    return s;
}

/// `clock_hz` must be what DriveLink's `bus.i2c` runs at (100 or 400 kHz).
inline F411Board blackpillI2c(uint32_t clock_hz = kI2cDefaultClockHz)
{
    F411Board s;
    s.name = "blackpill-i2c";
    s.board = baseBoard();
    s.board.hardware = &hw::kBoardWeactBlackpillF411AuxI2c;
    s.board.transport = link::Transport::I2c;
    s.board.node_id_base = kI2cAddressBase;
    s.board.strap_pins = kI2cStraps;
    s.board.transport_pins = kI2cPins;
    s.i2c = {clock_hz, kI2cUnit, kI2cPins[0], kI2cPins[1], kI2cSclAf, kI2cSdaAf};
    return s;
}

/// The aux link an F411 image runs (aux_controller/D-20), by `DRIVELINK_F411_LINK`'s value:
/// 0 `spi`, 1 `i2c` (400 kHz), 2 `i2c_100khz`. CMake passes the number as
/// `DRIVELINK_F411_LINK_IMAGE`.
enum class LinkImage : uint8_t { Spi = 0, I2c = 1, I2c100kHz = 2 };

inline F411Board boardFor(LinkImage image)
{
    switch (image) {
    case LinkImage::I2c:
        return blackpillI2c(kI2cDefaultClockHz);
    case LinkImage::I2c100kHz:
        return blackpillI2c(kI2cSlowClockHz);
    case LinkImage::Spi:
        break;
    }
    return blackpillSpi();
}

} // namespace aux_f411::blackpill
