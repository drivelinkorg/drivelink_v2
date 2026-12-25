// ESP-IDF hooks of the shared diag backend (multi_controller/D-118).

#include "diag_platform.hpp"

#include <cstring>

#include "core_os/error_category.hpp"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_timer.h"

namespace diag::platform {

uint64_t nowUs() { return static_cast<uint64_t>(esp_timer_get_time()); }

uint8_t resetReason() { return static_cast<uint8_t>(esp_reset_reason()); }

std::string_view firmwareVersion()
{
    const esp_app_desc_t *app = esp_app_get_description();
    return {app->version, strnlen(app->version, sizeof(app->version))};
}

drivelink::protocol::defs::ErrorCategory errorCategory(int32_t raw) { return core_os::errorCategory(raw); }

} // namespace diag::platform
