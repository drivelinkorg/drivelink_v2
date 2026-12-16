// STM32H7 GPIO: the common GPIO register layout, port clocks in RCC AHB4ENR.
#include "stm32_gpio/gpio.hpp"

#include "stm32h7xx.h"

namespace stm32_gpio {
namespace {

// RM0468 GPIO registers: two bits per pin in MODER, OSPEEDR and PUPDR.
constexpr uint32_t kModeOutput = 1U;
constexpr uint32_t kModeAlternate = 2U;
constexpr uint32_t kModeAnalog = 3U;
constexpr uint32_t kSpeedMedium = 1U;

GPIO_TypeDef &port(Pin pin) noexcept
{
    return *reinterpret_cast<GPIO_TypeDef *>(GPIOA_BASE + pin.port * (GPIOB_BASE - GPIOA_BASE));
}

class IrqMask {
public:
    IrqMask() noexcept : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask &) = delete;
    IrqMask &operator=(const IrqMask &) = delete;

private:
    uint32_t m_primask;
};

void setField2(volatile uint32_t &reg, uint8_t number, uint32_t value) noexcept
{
    const uint32_t shift = 2U * number;
    reg = (reg & ~(3U << shift)) | (value << shift);
}

} // namespace

void enablePort(Pin pin) noexcept
{
    if (!isValid(pin)) { return; }
    const IrqMask mask;
    RCC->AHB4ENR = RCC->AHB4ENR | (1U << pin.port);
    (void)RCC->AHB4ENR;
}

void setAlternate(Pin pin, uint8_t af, Pull pull) noexcept
{
    if (!isValid(pin) || af > 15U) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    const IrqMask mask;
    gpio.OTYPER = gpio.OTYPER & ~(1U << pin.number);
    setField2(gpio.OSPEEDR, pin.number, kSpeedMedium);
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(pull));
    auto &afr = gpio.AFR[pin.number / 8U];
    const uint32_t af_shift = 4U * (pin.number % 8U);
    afr = (afr & ~(15U << af_shift)) | (static_cast<uint32_t>(af) << af_shift);
    setField2(gpio.MODER, pin.number, kModeAlternate);
}

void setOutput(Pin pin, bool level) noexcept
{
    if (!isValid(pin)) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    write(pin, level);
    const IrqMask mask;
    gpio.OTYPER = gpio.OTYPER & ~(1U << pin.number);
    setField2(gpio.OSPEEDR, pin.number, kSpeedMedium);
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(Pull::None));
    setField2(gpio.MODER, pin.number, kModeOutput);
}

void setAnalog(Pin pin) noexcept
{
    if (!isValid(pin)) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    const IrqMask mask;
    setField2(gpio.MODER, pin.number, kModeAnalog);
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(Pull::None));
}

void write(Pin pin, bool level) noexcept
{
    if (!isValid(pin)) { return; }
    port(pin).BSRR = level ? (1U << pin.number) : (1U << (pin.number + 16U));
}

} // namespace stm32_gpio
