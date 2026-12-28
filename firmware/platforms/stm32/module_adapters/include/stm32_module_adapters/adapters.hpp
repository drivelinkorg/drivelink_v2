#pragma once

#include <cstdint>
#include <span>

#include "drivelink/hwcaps/mcu.hpp"

/// The STM32 backends of the pin module seams (`mod_motor/hardware.hpp`,
/// `mod_servo/hardware.hpp`) over `stm32_tim` and `stm32_gpio`. A layout's
/// `unit` names the timer (TIMn); the backend finds each pin's channel and
/// alternate function in the MCU's `hwcaps` table and never picks a unit.
namespace stm32_module_adapters {

/// The MCU whose pin table the backends read. Set once at startup, before
/// any module starts; until then every open fails with kErrInvalidArg.
void setMcu(const drivelink::hwcaps::Mcu &mcu) noexcept;

/// Where a pin serves `fn` on TIM`unit`: its channel (1..4) and alternate
/// function. False when the pin can't (no such pin, unit or mapping).
struct TimerPin {
    uint8_t channel = 0;
    uint8_t af = 0;
};
bool findTimerPin(uint8_t pin_code, drivelink::hwcaps::PinFunction fn, uint8_t unit, TimerPin &out) noexcept;

/// True when `pin_code` is a pin of the MCU set with setMcu().
bool isMcuPin(uint8_t pin_code) noexcept;

/// A bus pin, the function it needs and the alternate function that gives it.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): without defaults the compiler refuses one that leaves a value out
struct AltPin {
    uint8_t code;
    drivelink::hwcaps::PinFunction fn;
    uint8_t af = 0;
};

/// Fill in each pin's `af` for its function on `peripheral` unit `unit` (I2C
/// SDA on I2C1, SPI SCK on SPI2, ...). False when the MCU's table has no such
/// mapping for one of them.
bool findAltFunctions(drivelink::hwcaps::PeripheralKind peripheral, uint8_t unit,
                      std::span<AltPin> pins) noexcept;

} // namespace stm32_module_adapters
