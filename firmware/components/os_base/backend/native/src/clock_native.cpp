// The native clock: steady_clock since the process started, with the offset the
// tests and the vdev move (core_os/native_clock.hpp).

#include "core_os/clock.hpp"
#include "core_os/native_clock.hpp"

#include <atomic>
#include <chrono>

namespace core_os {

namespace {

using Clock = std::chrono::steady_clock;

const Clock::time_point s_epoch = Clock::now();
std::atomic<int64_t> s_boot_offset{0};

} // namespace

int64_t nowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - s_epoch).count()-s_boot_offset.load();
}

namespace native {
void skipTime(int64_t us) { s_boot_offset.fetch_sub(us); }
void resetBootClock() { s_boot_offset.store(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-s_epoch).count()); }
} // namespace native

} // namespace core_os
