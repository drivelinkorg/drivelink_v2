#pragma once

// The native tests' backend of pin_drive/pin_drive.hpp: it records every call. Fixed
// storage, since modules call it inside real-time ticks.

#include <array>
#include <atomic>
#include <cstdint>

#include "core_os/types.hpp"
#include "drivelink/hwcaps/types.hpp"

namespace fake_pin_drive {

/// The level last set on each pin (a `hwcaps` code), `Auto` while never set.
extern std::array<std::atomic<drivelink::hwcaps::DriveLevel>, 256> levels;
/// The calls since the last reset.
extern std::atomic<unsigned> sets;
/// What the next calls return; a failed call records nothing.
extern std::atomic<core_os::Err> error;

inline drivelink::hwcaps::DriveLevel level(uint8_t pin) { return levels[pin].load(); }

void reset();

/// The other fakes call it for each output they open: the STM32 drivers' own opens write a
/// speed, so a level set before the open is lost.
inline void opened(uint8_t pin) { levels[pin] = drivelink::hwcaps::DriveLevel::Auto; }

} // namespace fake_pin_drive
