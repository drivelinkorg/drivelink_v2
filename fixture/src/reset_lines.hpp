#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture::hw {

/// Initialize all open-drain reset and boot lines to Hi-Z (released).
void resetLinesInit();

/// Release all open-drain reset and boot lines to Hi-Z immediately.
void resetLinesReleaseAll();

/// Execute a RESET_TARGET request with strict open-drain signaling, serving USB CDC while delaying.
ResetTargetResponse resetLinesExecute(const ResetTargetRequest &req, bool (*poll_fn)());

/// Query current asserted-low bitmask (bit 0 = EN low, bit 1 = BOOT low) for `target_id`.
uint8_t resetLinesState(uint8_t target_id);

/// Return true if any reset or boot line is currently pulled low.
bool resetLinesAnyAsserted();

} // namespace drivelink::fixture::hw
