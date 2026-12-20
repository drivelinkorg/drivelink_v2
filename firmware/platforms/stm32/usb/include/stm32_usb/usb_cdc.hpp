#pragma once

#include <cstdint>
#include <memory>

#include "drivelink/link.hpp"
#include "stm32_usb/usb_lifecycle.hpp"

// The USB CDC device transport of an STM32 target (tinyusb, dwc2): the
// lifecycle, restarts and stats over UsbLifecycle. The target links
// -Wl,--wrap=dcd_event_handler and provides core_os::deviceIdentity(),
// its USB descriptors and tusb_config.h (README "UsbCdc").
namespace stm32_usb {

struct UsbCdcConfig {
    LossCallback loss_callback = nullptr;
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
    LifecycleState lifecycle_state = LifecycleState::Unconfigured;
};

// One controller owns USB for the lifetime of the running image.
std::unique_ptr<drivelink::link::ByteTransport> startUsbCdc(const UsbCdcConfig& config = {});
uint32_t usbStackFreeBytes();
UsbCdcStats usbCdcStats();

} // namespace stm32_usb
