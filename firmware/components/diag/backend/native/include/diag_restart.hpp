#pragma once

// Native only, with the device's diagnostics (drivelink_diag_device).

namespace diag::native {

/// Start the device's diagnostics as a boot does. A board's RAM starts afresh at each reset; a process that
/// boots several times calls this first at each boot: it takes the disarm handler out, empties the record
/// queue, clears every slot, instance slots included, and sets the `diag.*` periods to their defaults.
/// No core, loop or Reporter may run, and nothing may report meanwhile.
void restart();

} // namespace diag::native
