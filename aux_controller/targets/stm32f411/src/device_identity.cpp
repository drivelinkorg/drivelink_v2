#include "core_os/device_identity.hpp"

#include <cstring>
#include <span>

#include "stm32_core_os/device_identity.hpp"
#include "stm32_device.h"

extern "C" const uint8_t __build_id_note_start[];
extern "C" const uint8_t __build_id_note_end[];

const core_os::DeviceIdentity& core_os::deviceIdentity()
{
    // main() owns the first call, before USB can request its serial string.
    static const auto identity = [] {
        DeviceIdentity out;
        out.firmware_version = DRIVELINK_F411_VERSION;
        stm32_core_os::readUid(out, UID_BASE);
        // The build id: the first 8 bytes of the GNU build ID note's hash
        // (after its namesz, descsz, type and "GNU\0"), which app.ld keeps.
        constexpr std::size_t kHeader = 16;
        const auto note_size = static_cast<std::size_t>(__build_id_note_end - __build_id_note_start);
        uint32_t desc_size = 0;
        if (note_size >= kHeader) {
            std::memcpy(&desc_size, __build_id_note_start + 4, sizeof(desc_size));
        }
        if (desc_size >= 8 && note_size >= kHeader + desc_size) {
            stm32_core_os::writeBuildIdHex(out, std::span<const uint8_t>(__build_id_note_start + kHeader, 8));
        }
        return out;
    }();
    return identity;
}
