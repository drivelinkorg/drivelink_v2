// STM32 backend of mod_motor/hardware.hpp over stm32_tim and stm32_gpio.
// PWM outputs of one timer share it at one frequency; each output's force is
// its own channel's OCxM, changed with interrupts masked (multi_controller/D-67).
#include "mod_motor/hardware.hpp"

#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_tim/tim_math.hpp"
#include "stm32_tim/timer.hpp"

namespace mod_motor::hw {
namespace {

namespace hc = drivelink::hwcaps;
using stm32_module_adapters::findTimerPin;
using stm32_module_adapters::TimerPin;

class Stm32PwmDir final : public PwmDirOutput {
public:
    core_os::Err open(uint8_t unit, uint8_t pwm_pin, uint8_t dir_pin, uint32_t pwm_freq_hz)
    {
        TimerPin pin;
        const auto dir = stm32_gpio::fromCode(dir_pin);
        if (!findTimerPin(pwm_pin, hc::PinFunction::MotorPwm, unit, pin) || !stm32_gpio::isValid(dir) ||
            dir_pin == pwm_pin) {
            return stm32_tim::kErrInvalidArg;
        }
        const int32_t err = m_pwm.open(unit, pin.channel, {pwm_pin, pin.af}, pwm_freq_hz);
        if (err != stm32_tim::kOk) { return err; }
        m_dir = dir;
        stm32_gpio::setOutput(m_dir, false);
        return core_os::kOk;
    }

    core_os::Err write(float duty) override
    {
        // DIR first: high for negative, left as it is for zero (or NaN).
        if (duty < 0.F) {
            stm32_gpio::write(m_dir, true);
        } else if (duty > 0.F) {
            stm32_gpio::write(m_dir, false);
        }
        m_pwm.setCompare(stm32_tim::dutyToCompare(duty, m_pwm.period()));
        return core_os::kOk;
    }
    core_os::Err forceLow() override
    {
        m_pwm.forceLow();
        return core_os::kOk;
    }
    core_os::Err releaseForce() override
    {
        m_pwm.releaseForce();
        return core_os::kOk;
    }

private:
    stm32_tim::PwmChannel m_pwm; // its destructor forces low and releases the pin
    stm32_gpio::Pin m_dir{};     // stays driven at its last level
};

class Stm32Quadrature final : public QuadratureCounter {
public:
    core_os::Err open(uint8_t unit, uint8_t pin_a, uint8_t pin_b, bool pullup, uint16_t glitch_ns)
    {
        TimerPin a;
        TimerPin b;
        if (!findTimerPin(pin_a, hc::PinFunction::EncoderA, unit, a) ||
            !findTimerPin(pin_b, hc::PinFunction::EncoderB, unit, b) || a.channel > 2U || b.channel > 2U ||
            a.channel == b.channel) {
            return stm32_tim::kErrInvalidArg;
        }
        // A on CH2 counts the other way: the driver negates it.
        const bool swapped = a.channel == 2U;
        const stm32_tim::PinAf ch1 = swapped ? stm32_tim::PinAf{pin_b, b.af} : stm32_tim::PinAf{pin_a, a.af};
        const stm32_tim::PinAf ch2 = swapped ? stm32_tim::PinAf{pin_a, a.af} : stm32_tim::PinAf{pin_b, b.af};
        return m_counter.open(unit, ch1, ch2, swapped, pullup, glitch_ns);
    }

    core_os::Err read(QuadratureSample &sample) override
    {
        sample.count = m_counter.read();
        return core_os::kOk;
    }
    bool glitchCapped(uint32_t &applied_ns) const override
    {
        if (!m_counter.filter().capped) { return false; }
        applied_ns = m_counter.filter().applied_ns;
        return true;
    }

private:
    stm32_tim::EncoderCounter m_counter;
};

} // namespace

std::unique_ptr<PwmDirOutput> openPwmDir(uint8_t unit, uint8_t pwm_pin, uint8_t dir_pin, uint32_t pwm_freq_hz,
                                         core_os::Err &err)
{
    return core_os::openOrNull(std::make_unique<Stm32PwmDir>(), err,
                               [&](Stm32PwmDir &out) { return out.open(unit, pwm_pin, dir_pin, pwm_freq_hz); });
}

std::unique_ptr<QuadratureCounter> openQuadrature(uint8_t unit, uint8_t pin_a, uint8_t pin_b, bool pullup,
                                                  uint16_t glitch_ns, core_os::Err &err)
{
    return core_os::openOrNull(std::make_unique<Stm32Quadrature>(), err, [&](Stm32Quadrature &counter) {
        return counter.open(unit, pin_a, pin_b, pullup, glitch_ns);
    });
}

} // namespace mod_motor::hw
