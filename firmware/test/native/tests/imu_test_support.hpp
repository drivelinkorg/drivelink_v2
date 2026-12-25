#pragma once

// Shared arrangement for the imu.i2c native tests (imu_i2c I3).
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "core/status.hpp"
#include "core_os/native_diag.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "module_test_support.hpp"

namespace imu_test {

/// Every imu.i2c `InitFailed` report since the last reset.
inline std::vector<core_os::native::RecordedReport> initFailed()
{
    return module_test::reports(drivelink::protocol::defs::diag::codes::imu_i2c::kInitFailed);
}

/// Runs `fn`, a paused operation, on a config thread while `tick` keeps the
/// loop going, and returns its status.
template <typename Fn, typename Tick>
core::Status whileTicking(Fn fn, Tick tick)
{
    std::atomic<bool> done{false};
    core::Status status;
    std::thread config([&] {
        status = fn();
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        tick();
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    config.join();
    return status;
}

} // namespace imu_test
