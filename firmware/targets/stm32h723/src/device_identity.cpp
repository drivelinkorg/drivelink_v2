#include "core_os/device_identity.hpp"

#include "app_descriptor.hpp"
#include "stm32h7xx.h"

const core_os::DeviceIdentity& core_os::deviceIdentity()
{
    // Startup owns the first call, before USB can request its serial string.
    static const auto identity = [] {
        DeviceIdentity out;
        out.id_size = 12;
        out.firmware_version = DRIVELINK_H723_VERSION;
        const auto* uid = reinterpret_cast<const volatile uint8_t*>(UID_BASE);
        for (std::size_t i = 0; i < out.id_size; ++i) {
            out.id[i] = uid[i];
        }
        // The stamped descriptor's build ID (D-116); empty for an unstamped image.
        drivelink::protocol::AppDescriptor descriptor;
        if (target_stm32h723::readAppDescriptor(descriptor)) {
            out.image = descriptor.image;
            constexpr char hex[] = "0123456789abcdef";
            for (std::size_t i = 0; i < descriptor.build_id.size(); ++i) {
                const auto byte = descriptor.build_id[i];
                out.build_id[2 * i] = hex[byte >> 4];
                out.build_id[2 * i + 1] = hex[byte & 15];
            }
        }
        return out;
    }();
    return identity;
}
