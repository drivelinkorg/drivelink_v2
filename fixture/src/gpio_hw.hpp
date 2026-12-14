#pragma once

#include "drivelink/fixture/pin_policy.hpp"
#include "drivelink/fixture/protocol.hpp"

namespace drivelink::fixture::hw {

/// Shared firmware PinGuard instance enforcing ReadOnly, ResetOnly, and peripheral ownership.
PinGuard &pinGuard();

void gpioInitSafe();
void gpioReleaseAll();

GpioConfigResponse gpioConfigExecute(const GpioConfigRequest &req);
GpioReadResponse gpioReadExecute(const GpioReadRequest &req);
GpioWriteResponse gpioWriteExecute(const GpioWriteRequest &req);

} // namespace drivelink::fixture::hw
