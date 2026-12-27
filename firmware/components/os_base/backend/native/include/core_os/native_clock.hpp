#pragma once

// Native backend only: the offset that core_os::nowUs() applies.

#include <cstdint>

namespace core_os::native {

/// Move nowUs() ahead: a manually scheduled test spans seconds without waiting them out.
void skipTime(int64_t us);
/// Start nowUs() at 0 again, as a reboot does.
void resetBootClock();

} // namespace core_os::native
