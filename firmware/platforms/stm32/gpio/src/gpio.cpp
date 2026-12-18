// STM32 GPIO on the register layout every STM32 since the F2 shares. The
// port clock register is the family's (src/family/<family>/gpio_family.hpp).
#include "stm32_gpio/gpio.hpp"

#include "gpio_family.hpp"
#include "stm32_device.h"

namespace stm32_gpio {
namespace {

// GPIO registers (RM0468, RM0383): two bits per pin in MODER, OSPEEDR and PUPDR.
constexpr uint32_t kModeOutput = 1U;
constexpr uint32_t kModeAlternate = 2U;
constexpr uint32_t kModeAnalog = 3U;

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

void setDrive(GPIO_TypeDef &gpio, uint8_t number, Drive drive) noexcept
{
    gpio.OTYPER = drive == Drive::OpenDrain ? (gpio.OTYPER | (1U << number))
                                            : (gpio.OTYPER & ~(1U << number));
}

} // namespace

void enablePort(Pin pin) noexcept
{
    if (!isValid(pin)) { return; }
    const IrqMask mask;
    volatile uint32_t &enable = family::portClockEnable();
    enable = enable | (1U << pin.port);
    const uint32_t read_back = enable;
    (void)read_back;
}

void setAlternate(Pin pin, uint8_t af, Pull pull, Drive drive, Speed speed) noexcept
{
    if (!isValid(pin) || af > 15U) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    const IrqMask mask;
    setDrive(gpio, pin.number, drive);
    setField2(gpio.OSPEEDR, pin.number, static_cast<uint32_t>(speed));
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(pull));
    auto &afr = gpio.AFR[pin.number / 8U];
    const uint32_t af_shift = 4U * (pin.number % 8U);
    afr = (afr & ~(15U << af_shift)) | (static_cast<uint32_t>(af) << af_shift);
    setField2(gpio.MODER, pin.number, kModeAlternate);
}

void setOutput(Pin pin, bool level, Speed speed) noexcept
{
    if (!isValid(pin)) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    write(pin, level);
    const IrqMask mask;
    setDrive(gpio, pin.number, Drive::PushPull);
    setField2(gpio.OSPEEDR, pin.number, static_cast<uint32_t>(speed));
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(Pull::None));
    setField2(gpio.MODER, pin.number, kModeOutput);
}

void setOpenDrain(Pin pin, bool level, Pull pull) noexcept
{
    if (!isValid(pin)) { return; }
    enablePort(pin);
    auto &gpio = port(pin);
    write(pin, level);
    const IrqMask mask;
    setDrive(gpio, pin.number, Drive::OpenDrain);
    setField2(gpio.OSPEEDR, pin.number, static_cast<uint32_t>(Speed::Low));
    setField2(gpio.PUPDR, pin.number, static_cast<uint32_t>(pull));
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

bool read(Pin pin) noexcept
{
    if (!isValid(pin)) { return false; }
    return (port(pin).IDR & (1U << pin.number)) != 0U;
}

} // namespace stm32_gpio
