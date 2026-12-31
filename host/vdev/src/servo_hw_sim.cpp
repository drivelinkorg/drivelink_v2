// The servo backend of the simulated board, behind mod_servo/hardware.hpp. The rules are
// listed with their sources in model_rules.hpp.
#include "servo_hw_sim.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <mutex>

#include "board_models.hpp"
#include "mod_servo/hardware.hpp"

namespace vdev::models {
namespace {
using mod_servo::hw::ServoOutput;

// -- ESP32-S3: servo_hal's LedcPool -------------------------------------------

constexpr uint16_t kMinFreqHz = 50;
constexpr uint16_t kMaxFreqHz = 333;
constexpr size_t kLedcChannels = 8;
constexpr size_t kLedcTimers = 4;

struct LedcTimer {
    uint16_t freq_hz = 0;
    size_t users = 0; ///< the channels that run on it
};

std::mutex g_mutex; // guards the pins and timers
std::array<uint8_t, kLedcChannels> g_pins{};
std::array<LedcTimer, kLedcTimers> g_timers{};
std::array<PwmOutput, kLedcChannels> g_outputs{};

class Esp32Servo final : public ServoOutput {
public:
    ~Esp32Servo() override
    {
        if (m_output == nullptr) { return; }
        const std::lock_guard lock(g_mutex);
        m_output->close();
        --g_timers[m_timer].users;
    }

    core_os::Err open(uint8_t channel, uint8_t timer, uint8_t pin, uint16_t freq_hz)
    {
        if (!outputPin(pin) || freq_hz < kMinFreqHz || freq_hz > kMaxFreqHz || channel >= kLedcChannels ||
            timer >= kLedcTimers) {
            return errors().invalid_arg;
        }
        const std::lock_guard lock(g_mutex);
        for (size_t c = 0; c < kLedcChannels; ++c) {
            if (g_outputs[c].isOpen() && g_pins[c] == pin) { return errors().invalid_arg; }
        }
        LedcTimer &shared = g_timers[timer];
        if (g_outputs[channel].isOpen() || (shared.users > 0U && shared.freq_hz != freq_hz)) { return errors().taken; }
        shared.freq_hz = freq_hz;
        ++shared.users;
        g_pins[channel] = pin;
        m_timer = timer;
        m_output = &g_outputs[channel];
        m_output->open(1U << mod_servo::hw::kDutyResolutionBits);
        return core_os::kOk;
    }

    core_os::Err writeDuty(uint32_t duty_ticks) override
    {
        if (duty_ticks > mod_servo::hw::kMaxDutyTicks) { return errors().invalid_arg; }
        m_output->setCompare(duty_ticks);
        m_output->setForced(false);
        return core_os::kOk;
    }
    core_os::Err stop() override
    {
        m_output->setForced(true);
        return core_os::kOk;
    }
    uint32_t resolutionBits() const override { return mod_servo::hw::kDutyResolutionBits; }

private:
    PwmOutput *m_output = nullptr;
    uint8_t m_timer = 0;
};

} // namespace

const PwmOutput &ledcOutput(uint8_t channel) { return g_outputs.at(channel); }

} // namespace vdev::models

namespace mod_servo::hw {

using namespace vdev::models;

// The firmware's own servo_hw_stm32.cpp, renamed by the build like the motor's (motor_hw_sim.cpp).
decltype(openServoPwm) openStm32ServoPwm;

std::unique_ptr<ServoOutput> openServoPwm(uint8_t unit, uint8_t ledc_timer, uint8_t pwm_pin, uint16_t pwm_freq_hz,
                                          core_os::Err &err)
{
    if (family() == Family::Stm32h723) { return openStm32ServoPwm(unit, ledc_timer, pwm_pin, pwm_freq_hz, err); }
    return core_os::openOrNull(std::make_unique<Esp32Servo>(), err,
                               [&](Esp32Servo &out) { return out.open(unit, ledc_timer, pwm_pin, pwm_freq_hz); });
}

} // namespace mod_servo::hw
