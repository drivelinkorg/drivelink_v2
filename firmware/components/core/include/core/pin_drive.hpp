#pragma once

/// The pins' drive settings (`<pin>.drive`, a `hwcaps::DriveLevel`): whether a pin has a
/// level, and what a module needs to apply its own (README.md of the `pin_drive` component).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/instance.hpp"
#include "core_os/types.hpp"
#include "drivelink/hwcaps/types.hpp"
#include "drivelink/protocol/defs.hpp"

namespace core {

/// True unless `setting` is a fixed level that `pin` of `mcu` lacks (pin_drive/D-16). `auto` and an
/// unwired pin always pass: a pin is checked again when it is wired.
bool driveAvailable(const drivelink::hwcaps::Mcu *mcu, uint8_t pin, defs::PinFunction function, uint32_t setting);

/// An open pin of an instance and its drive setting.
struct DrivenPin {
    uint8_t pin = defs::kNoGpio;
    defs::PinFunction function{};
    drivelink::hwcaps::DriveLevel setting = drivelink::hwcaps::DriveLevel::Auto;
};

/// `PinDrives` without its size.
bool bindPinDrives(InstanceContext &ctx, std::span<DrivenPin> pins, OnChange on_change);
[[nodiscard]] core_os::Err applyPinDrives(const drivelink::hwcaps::Mcu *mcu, std::span<const DrivenPin> pins, uint32_t spi_hz);

/// The drive settings of a module's `N` output pins on this controller, bound from the
/// type's own pin needs.
///
/// `bind()` in `start()`, then `apply()` once the hardware is open, after every reopen, and
/// in the change hook: the settings are `locked_while_armed` and the pins fixed from start
/// on. A call takes a few short register writes, so the hook keeps the loop's rules.
template <size_t N> class PinDrives {
public:
    /// Bind every drive setting of the type to `on_change`. False when a bind was refused
    /// or the type doesn't have `N`.
    bool bind(InstanceContext &ctx, OnChange on_change)
    {
        m_mcu = ctx.mcu();
        return bindPinDrives(ctx, m_pins, on_change);
    }

    /// Set every wired pin to the level its setting means.
    /// @param spi_hz the clock the SPI driver reports, 0 while unknown. Only SPI pins use it.
    /// @return the first error. The other pins are set all the same.
    [[nodiscard]] core_os::Err apply(uint32_t spi_hz = 0) const { return applyPinDrives(m_mcu, m_pins, spi_hz); }

    /// The pins in the order of the type's needs, for a type whose pins are another controller's.
    std::span<const DrivenPin> pins() const { return m_pins; }

private:
    const drivelink::hwcaps::Mcu *m_mcu = nullptr;
    std::array<DrivenPin, N> m_pins{};
};

} // namespace core
