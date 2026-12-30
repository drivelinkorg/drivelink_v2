// The native clock: device time (rtos_native/device_clock.hpp) since the process started, with the
// offset the tests and the vdev move (core_os/native_clock.hpp).

#include "core_os/clock.hpp"
#include "core_os/native_clock.hpp"
#include "rtos_native/device_clock.hpp"

#include <atomic>

namespace core_os {

namespace {

std::atomic<int64_t> s_boot_us{rtos_util::native::deviceUs()}; ///< the device time at which nowUs() is 0

} // namespace

int64_t nowUs()
{
    return rtos_util::native::deviceUs() - s_boot_us.load();
}

namespace native {
void skipTime(int64_t us) { s_boot_us.fetch_sub(us); }
void resetBootClock() { s_boot_us.store(rtos_util::native::deviceUs()); }
void setClockWaits(bool waits) { rtos_util::native::setClockWaits(waits); }
} // namespace native

} // namespace core_os
