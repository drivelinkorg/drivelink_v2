#include "board_pins.hpp"

#include <cstddef>

#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"

namespace aux_f411 {
namespace {

namespace ac = drivelink::aux_common;

/// The strap pull-downs settle well within this many core cycles (a 40 kΩ
/// pull-down against the pin's few pF is under a microsecond).
constexpr uint32_t kStrapSettleSpins = 2000;

} // namespace

uint8_t initBoardPins(const ac::Board &b)
{
    if (b.driver_enable_pin != ac::kNoPin) {
        stm32_gpio::setOutput(stm32_gpio::fromCode(b.driver_enable_pin), false);
    }
    for (const uint8_t pin : b.strap_pins) {
        stm32_gpio::enablePort(stm32_gpio::fromCode(pin));
        // An input with only its pull-down: setOpenDrain releases the line
        // (no drive), and reading it gives the strap.
        stm32_gpio::setOpenDrain(stm32_gpio::fromCode(pin), true, stm32_gpio::Pull::Down);
    }
    for (uint32_t i = 0; i < kStrapSettleSpins; ++i) {
        __NOP();
    }
    uint8_t levels = 0;
    size_t i = 0;
    for (const uint8_t pin : b.strap_pins) {
        if (stm32_gpio::read(stm32_gpio::fromCode(pin))) {
            levels = static_cast<uint8_t>(levels | (1U << i));
        }
        stm32_gpio::setAnalog(stm32_gpio::fromCode(pin));
        ++i;
    }
    return levels;
}

void clockFailureLoop()
{
    stm32_gpio::setOutput(kLed, !kLedOn);
    for (bool on = true;; on = !on) {
        stm32_gpio::write(kLed, on ? kLedOn : !kLedOn);
        for (uint32_t i = 0; i < 400'000u; ++i) {
            __NOP();
        }
    }
}

} // namespace aux_f411
