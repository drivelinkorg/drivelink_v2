#pragma once

#include "drivelink/hwcaps/mcu.hpp"

namespace drivelink::vdev {

/// The simulated board's MCU, whose default levels are not worth a line. Before any module starts.
void setPinDriveMcu(const drivelink::hwcaps::Mcu &mcu);

} // namespace drivelink::vdev
