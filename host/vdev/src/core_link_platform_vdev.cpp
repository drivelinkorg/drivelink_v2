// What the device's CoreLink needs from its platform: the hooks of core_link_platform.hpp, the
// identity, and the two calls of the diag component, whose own backend isn't built natively.

#include "core_link_platform_vdev.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>

#include "core_link_platform.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/device_identity.hpp"
#include "core_os/native_file.hpp"

namespace
{
std::string s_firmware_version;
core_os::DeviceIdentity s_identity;
} // namespace

namespace vdev
{

void setIdentity(const drivelink::protocol::DeviceId &id, const std::string &firmware_version, const std::string &build_id,
                 const std::string &image)
{
    s_firmware_version = firmware_version;
    s_identity = {};
    static_assert(drivelink::protocol::kMaxDeviceIdBytes <= std::tuple_size_v<decltype(s_identity.id)>);
    std::copy_n(id.begin(), id.size(), s_identity.id.begin());
    s_identity.id_size = static_cast<uint8_t>(id.size());
    s_identity.firmware_version = s_firmware_version.c_str();
    std::copy_n(build_id.begin(), std::min(build_id.size(), s_identity.build_id.size() - 1), s_identity.build_id.begin());
    std::copy_n(image.begin(), std::min(image.size(), s_identity.image.size() - 1), s_identity.image.begin());
}

} // namespace vdev

namespace core_os
{
const DeviceIdentity &deviceIdentity() { return s_identity; }
} // namespace core_os

namespace core::platform
{

void benchCrash() { std::_Exit(vdev::kCrashExit); }

// vdev has no ROM loader to enter. It ends as the firmware does, by intent and not in a crash.
void prepareRebootToLoader()
{
    const bool clean = core_os::native::cleanBootFile() == core_os::kOk;
    std::cerr << "vdev: rebooted into the ROM loader, which vdev doesn't have\n";
    std::_Exit(clean ? vdev::kRomLoaderExit : EXIT_FAILURE);
}

std::array<uint8_t, 2> sampleCpuLoad(int64_t) { return {255, 255}; } // unavailable

} // namespace core::platform
