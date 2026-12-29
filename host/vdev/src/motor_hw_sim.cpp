// The motor backend of the simulated board, behind mod_motor/hardware.hpp. The rules are
// listed with their sources in model_rules.hpp.
#include "motor_hw_sim.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <utility>

#include "board_models.hpp"
#include "mod_motor/hardware.hpp"
#include "motor_axes.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_timers_sim.hpp"

namespace vdev::models {
namespace {
namespace hw = drivelink::hwcaps;
using mod_motor::hw::PwmDirOutput;
using mod_motor::hw::QuadratureCounter;
using mod_motor::hw::QuadratureSample;

// -- ESP32-S3: motor_hal and rotary_encoder_hal over ESP-IDF ------------------

constexpr uint32_t kMcpwmTimerHz = 10'000'000;    // CONFIG_MOTOR_HAL_TIMER_RESOLUTION_HZ
constexpr uint32_t kMcpwmPeriodLimit = 0x1'0000;  // a period must be below MCPWM_LL_MAX_COUNT_VALUE
constexpr uint32_t kPcntClockMhz = 80;            // the APB clock of the glitch filter
constexpr uint32_t kPcntMinGlitchNs = 13;         // pcnt_pool.cpp raises a shorter filter to this
constexpr uint32_t kPcntMaxGlitchTicks = 1023;    // PCNT_LL_MAX_GLITCH_WIDTH

/// The units of an exclusive S3 peripheral, each with one owner.
template <size_t N>
class UnitPool {
public:
    explicit UnitPool(hw::PeripheralKind kind) : m_kind(kind) {}
    bool exists(uint8_t unit) const
    {
        const hw::PeripheralPool *pool = hw::findPool(*board().mcu, m_kind);
        return pool != nullptr && unit < std::min<size_t>(pool->unit_count, N);
    }
    bool take(uint8_t unit)
    {
        const std::lock_guard lock(m_mutex);
        return !std::exchange(m_taken[unit], true);
    }
    void release(uint8_t unit)
    {
        const std::lock_guard lock(m_mutex);
        m_taken[unit] = false;
    }

private:
    hw::PeripheralKind m_kind;
    std::mutex m_mutex; // guards m_taken
    std::array<bool, N> m_taken{};
};

UnitPool<6> g_mcpwm_units{hw::PeripheralKind::Mcpwm};
UnitPool<4> g_pcnt_units{hw::PeripheralKind::Pcnt};
std::array<PwmOutput, 6> g_mcpwm_outputs{};

class Esp32Motor final : public PwmDirOutput {
public:
    ~Esp32Motor() override
    {
        if (m_output == nullptr) { return; }
        m_output->close();
        g_mcpwm_units.release(m_unit);
    }

    core_os::Err open(uint8_t unit, uint8_t pwm_pin, uint8_t dir_pin, uint32_t freq_hz)
    {
        if (!outputPin(pwm_pin) || !outputPin(dir_pin) || pwm_pin == dir_pin || !g_mcpwm_units.exists(unit) ||
            freq_hz == 0U || freq_hz > kMcpwmTimerHz) {
            return errors().invalid_arg;
        }
        if (!g_mcpwm_units.take(unit)) { return errors().taken; }
        const uint32_t period = (kMcpwmTimerHz + freq_hz / 2U) / freq_hz;
        if (period >= kMcpwmPeriodLimit) {
            g_mcpwm_units.release(unit);
            return errors().invalid_arg;
        }
        m_unit = unit;
        m_dir_pin = dir_pin;
        pinLevel(dir_pin).store(false);
        m_output = &g_mcpwm_outputs[unit];
        m_output->open(period);
        placeMotor({.unit = unit}, {.pwm = m_output, .dir_pin = dir_pin});
        return core_os::kOk;
    }

    core_os::Err write(float duty) override
    {
        const float wanted = std::isfinite(duty) ? std::clamp(duty, -1.0F, 1.0F) : 0.0F;
        // Cut down to whole ticks, in single precision like the driver.
        const auto compare = static_cast<uint32_t>(std::fabs(wanted) * static_cast<float>(m_output->period()));
        if (compare > 0U) { pinLevel(m_dir_pin).store(wanted < 0.0F); }
        m_output->setCompare(std::min(compare, m_output->period()));
        return core_os::kOk;
    }
    core_os::Err forceLow() override
    {
        m_output->setForced(true);
        return core_os::kOk;
    }
    core_os::Err releaseForce() override
    {
        m_output->setForced(false);
        return core_os::kOk;
    }

private:
    PwmOutput *m_output = nullptr;
    uint8_t m_unit = 0;
    uint8_t m_dir_pin = 0;
};

class Esp32Encoder final : public QuadratureCounter {
public:
    ~Esp32Encoder() override
    {
        if (m_open) { g_pcnt_units.release(m_unit); }
    }

    core_os::Err open(uint8_t unit, uint8_t pin_a, uint8_t pin_b, uint16_t glitch_ns)
    {
        if (!inputPin(pin_a) || !inputPin(pin_b) || pin_a == pin_b || !g_pcnt_units.exists(unit)) {
            return errors().invalid_arg;
        }
        if (!g_pcnt_units.take(unit)) { return errors().taken; }
        if (glitch_ns != 0U &&
            kPcntClockMhz * std::max<uint32_t>(glitch_ns, kPcntMinGlitchNs) / 1000U > kPcntMaxGlitchTicks) {
            g_pcnt_units.release(unit);
            return errors().invalid_arg;
        }
        m_unit = unit;
        m_open = true;
        m_counter.open({.unit = unit});
        return core_os::kOk;
    }

    core_os::Err read(QuadratureSample &sample) override
    {
        sample.count = static_cast<int32_t>(m_counter.read());
        return core_os::kOk;
    }

private:
    ShaftCounter m_counter;
    uint8_t m_unit = 0;
    bool m_open = false;
};

} // namespace

const PwmOutput &mcpwmOutput(uint8_t unit) { return g_mcpwm_outputs.at(unit); }

} // namespace vdev::models

namespace mod_motor::hw {

using namespace vdev::models;

// The H723's come from the firmware's own motor_hw_stm32.cpp, which the build renames so that both
// boards' can be here (CMakeLists.txt).
decltype(openPwmDir) openStm32PwmDir;
decltype(openQuadrature) openStm32Quadrature;

std::unique_ptr<PwmDirOutput> openPwmDir(uint8_t unit, uint8_t pwm_pin, uint8_t dir_pin, uint32_t pwm_freq_hz,
                                         core_os::Err &err)
{
    if (family() == Family::Esp32s3) {
        return core_os::openOrNull(std::make_unique<Esp32Motor>(), err,
                                   [&](Esp32Motor &m) { return m.open(unit, pwm_pin, dir_pin, pwm_freq_hz); });
    }
    auto output = openStm32PwmDir(unit, pwm_pin, dir_pin, pwm_freq_hz, err);
    stm32_module_adapters::TimerPin pin;
    if (output && stm32_module_adapters::findTimerPin(pwm_pin, drivelink::hwcaps::PinFunction::MotorPwm, unit, pin)) {
        placeMotor({.unit = unit, .channel = pin.channel},
                   {.pwm = &stm32PwmOutput(unit, pin.channel), .dir_pin = dir_pin});
    }
    return output;
}

std::unique_ptr<QuadratureCounter> openQuadrature(uint8_t unit, uint8_t pin_a, uint8_t pin_b, bool pullup,
                                                  uint16_t glitch_ns, core_os::Err &err)
{
    if (family() == Family::Stm32h723) { return openStm32Quadrature(unit, pin_a, pin_b, pullup, glitch_ns, err); }
    return core_os::openOrNull(std::make_unique<Esp32Encoder>(), err,
                               [&](Esp32Encoder &e) { return e.open(unit, pin_a, pin_b, glitch_ns); });
}

} // namespace mod_motor::hw
