#pragma once

// What vdev tells the device's CoreLink about itself.

#include <string>

#include "drivelink/protocol/identity_codec.hpp"

namespace vdev
{

/// The exit codes of vdev where a board would leave its firmware.
inline constexpr int kCrashExit = 86;     ///< the bench crash of --allow-crash
inline constexpr int kRomLoaderExit = 87; ///< reboot-to-loader (simulation/D-59)

/// What core_os::deviceIdentity() answers from now on. Call it while no CoreLink runs.
/// `build_id` and `image` take at most 16 characters.
void setIdentity(const drivelink::protocol::DeviceId &id, const std::string &firmware_version, const std::string &build_id,
                 const std::string &image);

} // namespace vdev
