#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core_os/types.hpp"
#include "mod_bus/i2c_registers.hpp"

namespace core { class InstanceContext; }

namespace mod_bus {

/// Blocking register access for one device. Only a non-real-time module's
/// boot, tick and paused action may use it. Driver waits use a bounded
/// tick-rounded timeout; see the backend (10..20 ms requested becomes
/// 20..30 ms per wait at 100 Hz).
class RegisterDevice {
public:
    virtual ~RegisterDevice() = default;
    [[nodiscard]] virtual core_os::Err read(uint8_t reg, std::span<uint8_t> out) = 0;
    [[nodiscard]] virtual core_os::Err write(uint8_t reg, std::span<const uint8_t> bytes) = 0;
    virtual void delayMs(uint32_t ms) = 0; // minimum settling time
};

/// The longest register write payload, after the register byte.
inline constexpr size_t kMaxRegisterWriteBytes = 22;

/// A `RegisterDevice` over `I2cRegisters` for one 7-bit address. A write
/// sends the register byte and its payload in one transfer; a read selects
/// the register and reads after a repeated START.
class I2cRegisterClient final : public RegisterDevice {
public:
    /// Points the client at a bus and address; no bus access.
    void bind(I2cRegisters &bus, uint8_t address)
    {
        m_bus = &bus;
        m_address = address;
    }

    [[nodiscard]] core_os::Err read(uint8_t reg, std::span<uint8_t> out) override;
    /// Refuses an empty payload or one longer than `kMaxRegisterWriteBytes`
    /// with -1, before any bus access.
    [[nodiscard]] core_os::Err write(uint8_t reg, std::span<const uint8_t> bytes) override;
    void delayMs(uint32_t ms) override { m_bus->delayMs(ms); }

private:
    I2cRegisters *m_bus = nullptr;
    uint8_t m_address = 0;
};

/// The `I2cRegisters` behind a module's `bus.i2c` ref, or null when the ref
/// is unset or the target has no register interface.
I2cRegisters *resolveI2cRegisters(const core::InstanceContext &ctx, uint16_t ref_id);

/// What a failed start reports in `InitFailed`: the error and its stage.
struct RegisterStart {
    core_os::Err err = 0;
    uint32_t stage = 0;
    explicit operator bool() const { return err == 0; }
};

/// The register client start sequence, during `start()`: attach `address`
/// with its per-tick `budget`, then run `init(stage)`, which
/// returns an error and sets the stage it failed at. When init fails and the
/// bus recovers a queued startup fault, init runs once more. When init still
/// fails, the address is detached. An attach failure reports `bus_stage`.
/// `init` is any callable `core_os::Err(uint32_t &)`, called in place.
template <typename Init>
RegisterStart startRegisterClient(I2cRegisters &bus, uint8_t address, RegisterBudget budget,
                                  uint32_t bus_stage, Init &&init)
{
    if (const auto err = bus.attachRegisters(address, budget)) {
        return {err, bus_stage};
    }
    uint32_t stage = 0;
    auto err = init(stage);
    if (err && bus.recoverStartupFault()) {
        // A failed write may have reached the device: initialize it again.
        err = init(stage);
    }
    if (err) {
        bus.detachRegisters(address);
        return {err, stage};
    }
    return {};
}

} // namespace mod_bus
