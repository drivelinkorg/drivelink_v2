// STM32 backend of mod_servo/hardware.hpp over stm32_tim. The servo's timer
// period is its frequency's, so the backend reports 16-bit ticks and scales
// them to the period's counts.
#include "mod_servo/hardware.hpp"

#include "stm32_module_adapters/adapters.hpp"
#include "stm32_tim/tim_math.hpp"
#include "stm32_tim/timer.hpp"

namespace mod_servo::hw {
namespace {

namespace hc = drivelink::hwcaps;

constexpr uint32_t kResolutionBits = 16;

class Stm32Servo final : public ServoOutput {
public:
    core_os::Err open(uint8_t unit, uint8_t ledc_timer, uint8_t pwm_pin, uint16_t pwm_freq_hz)
    {
        stm32_module_adapters::TimerPin pin;
        // An STM32 timer is its own frequency timer: there is no LEDC timer.
        if (ledc_timer != hc::kNoUnit ||
            !stm32_module_adapters::findTimerPin(pwm_pin, hc::PinFunction::ServoPwm, unit, pin)) {
            return stm32_tim::kErrInvalidArg;
        }
        return m_pwm.open(unit, pin.channel, {pwm_pin, pin.af}, pwm_freq_hz);
    }

    core_os::Err writeDuty(uint32_t duty_ticks) override
    {
        m_pwm.writeAndRelease(stm32_tim::scaleTicks(duty_ticks, kResolutionBits, m_pwm.period()));
        return core_os::kOk;
    }
    core_os::Err stop() override
    {
        m_pwm.forceLow();
        return core_os::kOk;
    }
    uint32_t resolutionBits() const override { return kResolutionBits; }

private:
    stm32_tim::PwmChannel m_pwm; // its destructor forces low and releases the pin
};

} // namespace

std::unique_ptr<ServoOutput> openServoPwm(uint8_t unit, uint8_t ledc_timer, uint8_t pwm_pin, uint16_t pwm_freq_hz,
                                          core_os::Err &err)
{
    return core_os::openOrNull(std::make_unique<Stm32Servo>(), err,
                               [&](Stm32Servo &out) { return out.open(unit, ledc_timer, pwm_pin, pwm_freq_hz); });
}

} // namespace mod_servo::hw
