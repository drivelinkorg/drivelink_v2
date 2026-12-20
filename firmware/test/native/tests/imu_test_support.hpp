#pragma once

// Shared arrangement for the imu.i2c native tests (imu_i2c I3).
#include <vector>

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

} // namespace imu_test
