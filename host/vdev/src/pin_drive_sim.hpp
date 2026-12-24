#pragma once

#include "drivelink/hwcaps/mcu.hpp"

namespace drivelink::vdev {

/// Every pin back at its default, as a chip reset leaves it. `mcu`, the simulated board's,
/// says which levels those are. Before any module starts.
void resetPinDrive(const drivelink::hwcaps::Mcu &mcu);

} // namespace drivelink::vdev
