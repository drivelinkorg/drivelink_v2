#pragma once

// Native backend only: the fakes behind core_os/boot_info.hpp, for the tests.
// The crash counter is a process-wide variable, so it survives a `Core` being
// destroyed and built again (a simulated reboot), like RTC memory does.

#include <cstdint>

#include "core_os/boot_info.hpp"

namespace core_os::native {

/// What `resetWasCrash()` answers from now on.
void setResetWasCrash(bool crash);

/// How many times `reboot()` was called.
uint32_t rebootCount();

/// What `reboot()` does after counting; null (the default): nothing, so it returns. On a device
/// `reboot()` doesn't return. A handler gets there by throwing, for the caller's thread to
/// catch below everything that must not go on (the vdev does so around CoreLink's task).
/// Set it while no task runs that may reboot.
void setRebootHandler(void (*handler)(void *ctx), void *ctx);

/// What `firmwareVersion()` answers from now on (0.0.0 until set).
void setFirmwareVersion(FirmwareVersion version);

/// Back to a power-on: no crash reset, crash counter 0, no reboots.
void resetBootInfo();

} // namespace core_os::native
