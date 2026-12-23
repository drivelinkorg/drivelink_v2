// A pin's output drive on the STM32 (pin_drive/pin_drive.hpp): its OSPEEDR field, and the I/O
// compensation cell for a level whose rating needs it.

#include "pin_drive/pin_drive.hpp"

#include "stm32_gpio/compensation.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"

namespace pin_drive {

core_os::Err set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    constexpr core_os::Err kErrInvalidArg = -22;
    if (!stm32_module_adapters::isMcuPin(pin) ||
        level.register_value > static_cast<uint8_t>(stm32_gpio::Speed::VeryHigh)) {
        return kErrInvalidArg;
    }
    if (level.compensation) {
        stm32_gpio::enableCompensation();
    }
    stm32_gpio::setSpeed(stm32_gpio::fromCode(pin), static_cast<stm32_gpio::Speed>(level.register_value));
    return core_os::kOk;
}

} // namespace pin_drive
