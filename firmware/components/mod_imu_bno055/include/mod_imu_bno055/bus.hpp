#pragma once
#include "core_os/types.hpp"
#include <span>

namespace mod_imu_bno055 {
// Blocking interface; only a non-real-time module's boot, tick and paused
// action may use it. Driver waits use a bounded tick-rounded timeout; see
// the backend (10..20 ms requested becomes 20..30 ms per wait at 100 Hz).
class Bus {
public:
    virtual ~Bus() = default;
    virtual core_os::Err read(uint8_t reg, std::span<uint8_t> out) = 0;
    virtual core_os::Err write(uint8_t reg, std::span<const uint8_t> bytes) = 0;
    virtual void delayMs(uint32_t ms) = 0; // minimum settling time
};
} // namespace mod_imu_bno055
