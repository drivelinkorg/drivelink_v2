#pragma once

/// What an F411 aux board file gives: the common `Board` (transport, node id,
/// straps, hardware table, limits) plus the F411 transport's own pins, as
/// hwcaps pin codes (`hwcaps::stm32Pin()`), and their peripheral. Pure: board
/// files and this header build natively for the aux-native tests.

#include <cstdint>

#include "drivelink/aux_common/board.hpp"

namespace aux_f411 {

/// The SPI slave on SPI2 (AF5), with hardware NSS.
struct SpiPins {
    uint8_t nss = 0;
    uint8_t sck = 0;
    uint8_t miso = 0;
    uint8_t mosi = 0;
    /// The alternate function of all four pins.
    uint8_t af = 0;
    /// The SPI peripheral number (SPI2 is 2).
    uint8_t unit = 0;
    /// SPI mode 0..3; it must match DriveLink's `bus.spi` `spi_mode`.
    uint8_t mode = 0;
};

/// The I2C slave (Phase 9d): SCL and SDA take different alternate functions
/// on the F411 (I2C2 SCL on PB10 is AF4, SDA on PB3 AF9).
struct I2cPins {
    /// DriveLink's `bus.i2c` `clock_hz`: the exchange-start estimate counts
    /// bit times at this clock.
    uint32_t clock_hz = 400000;
    /// The I2C peripheral number (I2C2 is 2).
    uint8_t unit = 0;
    uint8_t scl = 0;
    uint8_t sda = 0;
    uint8_t scl_af = 0;
    uint8_t sda_af = 0;
};

struct F411Board {
    const char *name = "";
    drivelink::aux_common::Board board;
    /// Used when `board.transport` is SPI.
    SpiPins spi;
    /// Used when `board.transport` is I2C.
    I2cPins i2c;
};

} // namespace aux_f411
