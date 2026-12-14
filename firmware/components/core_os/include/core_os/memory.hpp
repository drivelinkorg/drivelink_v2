#pragma once

#include <cstddef>
#include <cstdint>

namespace core_os {

/// The free internal heap, in bytes. Call it at setup only. Natively it is
/// unlimited unless a test sets it (`native::setFreeInternalBytes`).
size_t freeInternalBytes();

/// The PSRAM this device brought up at boot, and the mode it runs in.
enum class PsramMode : uint8_t {
    None = 0,  ///< no PSRAM: not built in, not found, or failed to start
    Quad = 1,  ///< quad (4-line) PSRAM
    Octal = 2, ///< octal (8-line) PSRAM
};

/// What PSRAM came up at boot (`PsramMode::None` when none did). The core
/// closes the board's pin groups from it (`core::closedPinGroups()`). The
/// answer is fixed after boot. Natively it is `None` unless a test or vdev sets
/// it (`native::setPsramMode`); the STM32 targets have none.
PsramMode psramMode();

} // namespace core_os
