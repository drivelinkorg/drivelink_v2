#pragma once

// The block the F411's bootloader and app share at the top of SRAM
// (memory_map.json "shared", the linkers' .shared_block; aux_controller/D-25, aux_controller/D-26): the
// request word the app sets before it resets into the bootloader, the
// bootloader's handoff for the app's boot line, and the session words (aux_controller/D-13).
// Neither image's startup touches it, so it keeps its contents across NRST,
// IWDG and software resets and is garbage after power-up (each field has its
// own check).

#include <cstdint>

#include "aux_f411/session_seed.hpp"
#include "drivelink/aux_bootloader/shared_block.hpp"

namespace aux_f411 {

drivelink::aux_bootloader::SharedBlock &sharedBlock();

/// This boot's session id (aux_controller/D-13) from `noise` and the last boot's id in the
/// shared block (the app's or the bootloader's), which it then replaces.
uint16_t takeSessionId(const SessionNoise &noise);

} // namespace aux_f411
