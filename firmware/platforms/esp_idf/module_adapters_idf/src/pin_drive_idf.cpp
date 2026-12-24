// A pin's output drive on ESP-IDF (pin_drive/pin_drive.hpp). The IDF call checks the pin and
// swaps the two values that GPIO17 and GPIO18 have exchanged. No IDF driver or pin reset
// writes the drive, so a level stays until the next call.

#include "pin_drive/pin_drive.hpp"

#include "driver/gpio.h"

namespace pin_drive {

core_os::Err set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    return gpio_set_drive_capability(static_cast<gpio_num_t>(pin), static_cast<gpio_drive_cap_t>(level.register_value));
}

} // namespace pin_drive
