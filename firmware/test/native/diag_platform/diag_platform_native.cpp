// The platform hooks of the device's diagnostics (diag_platform.hpp) in diag_reporter_tests. The test
// owns the clock and can hold the reporter's task where it reads it (diag_reporter_rig.hpp).

#include "diag_platform.hpp"
#include "diag_reporter_rig.hpp"
#include "rtos_backend.hpp"

namespace diag::platform {

using namespace diag_reporter_test;

uint64_t nowUs()
{
    // The reporter is the only task that asks. The test's own reports don't stop here.
    if (rtos_util::detail::currentTask() != nullptr) { g_gate.pass(); }
    return g_now_us.load();
}
uint8_t resetReason() { return kResetReason; }
std::string_view firmwareVersion() { return kVersion; }
drivelink::protocol::defs::ErrorCategory errorCategory(int32_t raw)
{
    using Category = drivelink::protocol::defs::ErrorCategory;
    return raw == 0 ? Category::Ok : raw == kTimeoutError ? Category::Timeout : Category::Fail;
}

} // namespace diag::platform
