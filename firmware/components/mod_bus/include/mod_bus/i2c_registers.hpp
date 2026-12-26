#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core_os/types.hpp"

namespace mod_bus {

inline constexpr uint32_t kI2cRegistersInterface = 0x49324352; // I2CR

/// The most a register client moves in one regular tick: its transfers, and the
/// bytes they carry after their register bytes (imu_i2c/D-17).
struct RegisterBudget {
    size_t transfers = 1;
    size_t bytes = 0;
    bool operator==(const RegisterBudget &) const = default;
};

/// Synchronous access for a register device on the owning non-real-time loop.
/// Start may claim an address and undo a failed start. The bus owns its handles,
/// so clients must not use this interface from their destructors.
class I2cRegisters {
public:
    virtual ~I2cRegisters() = default;
    /// Claim the address and reserve `budget` per tick. Refuses a budget with
    /// no transfer or no bytes.
    [[nodiscard]] virtual core_os::Err attachRegisters(uint8_t address, RegisterBudget budget) = 0;
    /// Change an attached client's budget. The client calls it in its own tick
    /// when what it reads changes, for example with the loop's period.
    virtual void setRegisterBudget(uint8_t address, RegisterBudget budget) = 0;
    virtual void detachRegisters(uint8_t address) = 0;

    /// Service a queued bus fault once during client startup, before loop ticks.
    /// Returns true if the controller and active handles were restored.
    virtual bool recoverStartupFault() = 0;

    /// Write TX and, with nonempty RX, issue a repeated START and read.
    /// Called from start, from the client's regular tick within its budget, or
    /// from an acknowledged pause.
    [[nodiscard]] virtual core_os::Err transferRegisters(uint8_t address, std::span<const uint8_t> tx,
                                           std::span<uint8_t> rx) = 0;
    virtual void delayMs(uint32_t ms) = 0;
};

} // namespace mod_bus
