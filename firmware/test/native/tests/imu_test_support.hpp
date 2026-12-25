#pragma once

// Shared arrangement for the imu.i2c native tests (imu_i2c I3).
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "core/status.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"

namespace imu_test {

/// Manual scheduling for a fixture's lifetime, the core included, with fresh
/// diagnostics and the fake bus that `install` sets up.
struct ManualScheduling {
    explicit ManualScheduling(void (*install)())
    {
        core_os::native::setManualScheduling(true);
        core_os::native::resetBootInfo();
        core_os::native::resetRecordedDiag();
        install();
    }
    ~ManualScheduling() { core_os::native::setManualScheduling(false); }
};

/// Every imu.i2c `InitFailed` report since the last reset.
inline std::vector<core_os::native::RecordedReport> initFailed()
{
    namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;
    std::vector<core_os::native::RecordedReport> out;
    for (const auto &r : core_os::native::recordedReports()) {
        if (r.code.source == codes::kInitFailed.source && r.code.code == codes::kInitFailed.code) {
            out.push_back(r);
        }
    }
    return out;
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
