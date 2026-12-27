#pragma once

#include <cstdint>

#include "core_os/types.hpp"
#include "drivelink/hwcaps/types.hpp"

namespace pin_drive {

/// Set the output drive of `pin` (a `hwcaps` code) to `level`, an entry of the MCU's own
/// table, and change nothing else about the pin (pin_drive/D-27). The pin is configured
/// already: a driver's open or reopen may write a drive of its own.
///
/// A short register write without a wait or an allocation, so a loop may call it in its
/// tick. Safe from any task: the write is atomic against the port's other pins, so only an
/// edge on this pin at that moment can see either level.
[[nodiscard]] core_os::Err set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level);

} // namespace pin_drive
