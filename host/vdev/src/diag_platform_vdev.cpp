// What the device's diagnostics need from their platform (diag_platform.hpp).

#include "diag_platform.hpp"

#include "build_info.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"

namespace diag::platform
{

uint64_t nowUs() { return static_cast<uint64_t>(core_os::nowUs()); }

// Of the list in docs/protocol/diag.md: panic or unknown (simulation/D-79).
uint8_t resetReason() { return core_os::resetWasCrash() ? 4 : 0; }

std::string_view firmwareVersion() { return drivelink::vdev::version(); }

drivelink::protocol::defs::ErrorCategory errorCategory(int32_t raw)
{
    using Category = drivelink::protocol::defs::ErrorCategory;
    return raw == 0 ? Category::Ok : Category::Fail;
}

} // namespace diag::platform
