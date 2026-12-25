// The real-time guard on the devices: the guarded checks run natively only
// (backend/native/src/realtime_native.cpp).

#include "core_os/realtime.hpp"

namespace core_os {

bool enterRealtime(bool) noexcept { return false; }
void leaveRealtime(bool) noexcept {}
bool realtimeActive() noexcept { return false; }
void recordRealtimeViolation() noexcept {}
uint64_t realtimeViolations() noexcept { return 0; }

} // namespace core_os
