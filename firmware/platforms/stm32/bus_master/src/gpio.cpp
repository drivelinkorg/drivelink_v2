// bus_master's pin checks, error values and BOOT0 output on the STM32 (the
// task sleep is backend/freertos's). Pins are hwcaps codes, checked against
// the MCU table the target set
// with stm32_module_adapters::setMcu().

#include "bus_master/gpio.hpp"

#include "drivelink/protocol/defs.hpp"
#include "errors.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"

namespace bus_master {

bool validInputPin(uint8_t pin) { return stm32_module_adapters::isMcuPin(pin); }
bool validOutputPin(uint8_t pin) { return stm32_module_adapters::isMcuPin(pin); }
core_os::Err invalidPinError() { return stm32_bus::kErrInvalidArg; }
core_os::Err unavailablePortError() { return stm32_bus::kErrBusy; }

Boot0::~Boot0() { reset(); }

void Boot0::reset()
{
    if (m_pin >= 0) {
        stm32_gpio::setAnalog(stm32_gpio::fromCode(static_cast<uint8_t>(m_pin)));
        m_pin = -1;
    }
}

core_os::Err Boot0::open(uint8_t pin)
{
    if (pin == drivelink::protocol::defs::kNoGpio) {
        return core_os::kOk;
    }
    if (!validOutputPin(pin)) {
        return stm32_bus::kErrInvalidArg;
    }
    // setOutput() loads the latch low before MODER enables the output.
    m_pin = pin;
    stm32_gpio::setOutput(stm32_gpio::fromCode(pin), false);
    return core_os::kOk;
}

core_os::Err Boot0::set(bool high)
{
    if (m_pin >= 0) {
        stm32_gpio::write(stm32_gpio::fromCode(static_cast<uint8_t>(m_pin)), high);
    }
    return core_os::kOk;
}

} // namespace bus_master
