#pragma once

// Native backend only: the offset that core_os::nowUs() applies, and the clock that waits.

#include <cstdint>

namespace core_os::native {

/// Move nowUs() ahead: a manually scheduled test spans seconds without waiting them out.
void skipTime(int64_t us);
/// Start nowUs() at 0 again, as a reboot does.
void resetBootClock();
/// The loops and the monitor that start from now on hold the time: it doesn't pass a deadline before
/// its body has started, so a pause of the PC is no overrun (os_base/README.md). Off at first.
/// Change it only while none runs.
void setClockWaits(bool waits);

} // namespace core_os::native
