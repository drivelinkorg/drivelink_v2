#pragma once

#include <span>

#include "core_os/types.hpp"

namespace mod_bus {

inline constexpr uint32_t kI2cRegistersInterface = 0x49324352; // I2CR

/// Synchronous access for a register device on the owning non-real-time loop.
/// Start may claim an address and undo a failed start. The bus owns its handles,
/// so clients must not use this interface from their destructors.
class I2cRegisters {
public:
    virtual ~I2cRegisters() = default;
    /// Reserve one register selection and `sample_bytes` read bytes per tick.
    virtual core_os::Err attachRegisters(uint8_t address, size_t sample_bytes) = 0;
    virtual void detachRegisters(uint8_t address) = 0;

    /// Service a queued bus fault once during client startup, before loop ticks.
    /// Returns true if the controller and active handles were restored.
    virtual bool recoverStartupFault() = 0;

    /// Write TX and, with nonempty RX, issue a repeated START and read.
    /// Called from start, once per regular tick, or from an acknowledged pause.
    virtual core_os::Err transferRegisters(uint8_t address, std::span<const uint8_t> tx,
                                           std::span<uint8_t> rx) = 0;
    virtual void delayMs(uint32_t ms) = 0;
};

} // namespace mod_bus
