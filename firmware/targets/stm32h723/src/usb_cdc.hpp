#pragma once

#include <cstdint>
#include <memory>

#include "drivelink/link.hpp"
#include "stm32_usb/usb_lifecycle.hpp"

namespace target_stm32h723 {

struct UsbCdcConfig {
    stm32_usb::LossCallback loss_callback = nullptr;
    void* loss_ctx = nullptr;
};

struct UsbCdcStats {
    uint32_t progress = 0u;
    uint32_t restarts_attempted = 0u;
    uint32_t restarts_failed = 0u;
    uint32_t last_restart_us = 0u;
    uint32_t max_restart_us = 0u;
    uint32_t bus_resets = 0u;
    uint32_t suspends = 0u;
    uint32_t queue_overflows = 0u;
    stm32_usb::LifecycleState lifecycle_state = stm32_usb::LifecycleState::Unconfigured;
};

// One controller owns USB for the lifetime of the running image.
std::unique_ptr<drivelink::link::ByteTransport> startUsbCdc(const UsbCdcConfig& config = {});
uint32_t usbStackFreeBytes();
UsbCdcStats usbCdcStats();

} // namespace target_stm32h723
