#include "core_os/device_identity.hpp"

#include "app_descriptor.hpp"
#include "stm32_core_os/device_identity.hpp"
#include "stm32h7xx.h"

const core_os::DeviceIdentity& core_os::deviceIdentity()
{
    // Startup owns the first call, before USB can request its serial string.
    static const auto identity = [] {
        DeviceIdentity out;
        out.firmware_version = DRIVELINK_H723_VERSION;
        stm32_core_os::readUid(out, UID_BASE);
        // The stamped descriptor's build ID (multi_controller/D-116); empty for an unstamped image.
        drivelink::protocol::AppDescriptor descriptor;
        if (target_stm32h723::readAppDescriptor(descriptor)) {
            out.image = descriptor.image;
            stm32_core_os::writeBuildIdHex(out, descriptor.build_id);
        }
        return out;
    }();
    return identity;
}
