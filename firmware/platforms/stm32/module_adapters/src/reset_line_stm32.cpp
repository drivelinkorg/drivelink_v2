// The aux's NRST line on the STM32 (mod_aux_link/reset_line.hpp): an
// open-drain GPIO, released (high) before it becomes an output, so the line
// never glitches low. Closing returns the pin to analog (high-Z).

#include "mod_aux_link/reset_line.hpp"

#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"

namespace mod_aux_link::hw {
namespace {

constexpr core_os::Err kErrInvalidArg = -22;

class Stm32ResetLine final : public ResetLine {
public:
    explicit Stm32ResetLine(stm32_gpio::Pin pin) : m_pin(pin) {}
    ~Stm32ResetLine() override
    {
        stm32_gpio::write(m_pin, true);
        stm32_gpio::setAnalog(m_pin);
    }

    Stm32ResetLine(const Stm32ResetLine &) = delete;
    Stm32ResetLine &operator=(const Stm32ResetLine &) = delete;

    core_os::Err hold(bool in_reset) override
    {
        stm32_gpio::write(m_pin, !in_reset);
        return core_os::kOk;
    }

private:
    stm32_gpio::Pin m_pin;
};

} // namespace

std::unique_ptr<ResetLine> openResetLine(uint8_t pin, core_os::Err &err)
{
    const stm32_gpio::Pin gpio = stm32_gpio::fromCode(pin);
    if (!stm32_module_adapters::isMcuPin(pin) || !stm32_gpio::isValid(gpio)) {
        err = kErrInvalidArg;
        return nullptr;
    }
    // setOpenDrain() loads the output latch (released) before MODER makes
    // the pin an output. No pull: the aux's EN has its own pull-up.
    stm32_gpio::setOpenDrain(gpio, true);
    err = core_os::kOk;
    return std::make_unique<Stm32ResetLine>(gpio);
}

} // namespace mod_aux_link::hw
