#pragma once

// One simulated I2C register device: what a sensor model offers a bus.
#include <cstdint>
#include <span>

#include "core_os/types.hpp"

namespace i2c_sim {

/// The bus errors a transfer reports: the device didn't acknowledge, or the
/// transfer timed out. A host maps them to its own master's errors (the
/// native tests' fake bus master uses the same numbers).
inline constexpr core_os::Err kNack = 1;
inline constexpr core_os::Err kTimeout = 2;

class Device {
public:
    virtual ~Device() = default;
    /// A register write: the register byte, then `data` (auto-increment).
    [[nodiscard]] virtual core_os::Err write(uint8_t reg, std::span<const uint8_t> data) = 0;
    /// A register-select read of `out.size()` bytes from `reg`.
    [[nodiscard]] virtual core_os::Err read(uint8_t reg, std::span<uint8_t> out) = 0;
    /// A bus sleep, for a device on a simulated clock (a host whose clock
    /// already includes its sleeps doesn't forward them).
    virtual void sleep(uint32_t ms) = 0;
    /// Power-on: the registers at their reset values.
    virtual void powerOn() = 0;
    /// A reset the master didn't ask for, as after a brown-out.
    virtual void spontaneousReset() = 0;
};

} // namespace i2c_sim
