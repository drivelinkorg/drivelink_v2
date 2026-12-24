#pragma once

/// Which output drive level a pin gets: the lookup of an MCU's levels, and the one function
/// that turns a setting into a fixed level for the firmware, the aux link and the host
/// (pin_drive/D-9, pin_drive/D-21).

#include <cstdint>

#include "drivelink/hwcaps/mcu.hpp"
#include "drivelink/hwcaps/types.hpp"

namespace drivelink::hwcaps {

/// The MCU's entry for `level`, or nullptr when the chip lacks it (`Auto` included).
const DriveLevelDesc *findDriveLevel(const Mcu &mcu, DriveLevel level) noexcept;

/// The highest level `pin` may run at: its own limit, or the chip's highest level.
/// `Auto` when the MCU has no such pin or no drive levels.
DriveLevel driveLimit(const Mcu &mcu, uint8_t pin) noexcept;

/// The fixed level that `setting` means on `pin`, for the function `fn` it serves: what to
/// write (`register_value`, `compensation`) and what it is rated for.
///
/// A fixed `setting` gives that level, or nullptr when the chip or the pin lacks it: it is
/// never rounded (pin_drive/D-16). `Auto` gives the pin's default level. On an SPI pin of a chip
/// with ratings it gives the lowest level from there up whose rating is at least twice
/// `spi_hz`, or the highest one, and never more than the pin's limit.
///
/// @param spi_hz the clock the SPI driver reports, not the requested one. 0 while it isn't
///        known, which gives the default level. Ignored unless `fn` is an SPI function
///        (`SpiMiso` is an output on an SPI slave).
/// @return nullptr also for a pin the MCU doesn't have and an MCU without drive levels.
const DriveLevelDesc *resolveDrive(const Mcu &mcu, uint8_t pin, PinFunction fn, DriveLevel setting,
                                   uint32_t spi_hz) noexcept;

} // namespace drivelink::hwcaps
