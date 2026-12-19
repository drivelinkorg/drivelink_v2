#pragma once

// Manual scheduling for the aux module tests: the test ticks the loops
// itself, with clean recorded diagnostics and a known firmware version.

#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"

struct Manual {
    Manual()
    {
        core_os::native::setManualScheduling(true);
        core_os::native::resetRecordedDiag();
        core_os::native::resetBootInfo();
        core_os::native::setFirmwareVersion({0, 7, 1});
    }
    ~Manual()
    {
        core_os::native::setManualScheduling(false);
        core_os::native::resetRecordedDiag();
        core_os::native::setFirmwareVersion({});
    }
};
