#pragma once

#include <cstdint>
#include <span>

#include "stm32_gpio/irq_mask.hpp"

namespace stm32_gpio {

/// The row of a driver's unit table for peripheral number `unit`, or null.
template <typename Info>
[[nodiscard]] const Info *findUnit(std::span<const Info> units, uint8_t unit) noexcept
{
    for (const auto &info : units) {
        if (info.unit == unit) { return &info; }
    }
    return nullptr;
}

/// Which driver object owns each peripheral number up to `kMaxUnit`: one owner
/// at a time, and the one the unit's interrupts are handed to. A driver keeps
/// one in static storage.
template <typename Owner, uint8_t kMaxUnit>
class UnitClaims {
public:
    [[nodiscard]] static constexpr bool covers(uint8_t unit) noexcept { return unit <= kMaxUnit; }

    /// Make `owner` the unit's owner; false when it has one. The unit must be covered.
    [[nodiscard]] bool claim(uint8_t unit, Owner &owner) noexcept
    {
        const IrqMask mask;
        if (m_owners[unit] != nullptr) { return false; }
        m_owners[unit] = &owner;
        return true;
    }

    /// The unit is free again. The unit must be covered. Call it with interrupts masked, in the
    /// section that turns the unit's interrupts off, so no handler sees a released unit.
    void release(uint8_t unit) noexcept { m_owners[unit] = nullptr; }

    /// The unit's owner, or null when it has none or is not covered.
    [[nodiscard]] Owner *owner(uint8_t unit) const noexcept { return covers(unit) ? m_owners[unit] : nullptr; }

private:
    Owner *m_owners[kMaxUnit + 1U]{};
};

} // namespace stm32_gpio
