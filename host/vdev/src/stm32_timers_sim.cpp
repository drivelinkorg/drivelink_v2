// stm32_tim/timer.hpp and the part of stm32_gpio/gpio.hpp that the motor adapter uses, over
// simulated pins. Who may have a timer follows the driver's rules (model_rules.hpp); its
// arithmetic is the driver's own (stm32_tim/tim_math.hpp).
#include "stm32_timers_sim.hpp"

#include <algorithm>
#include <array>
#include <mutex>

#include "board_models.hpp"
#include "motor_axes.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_tim/timer.hpp"
#include "target_config.hpp"

namespace vdev::models {
namespace {
namespace hw = drivelink::hwcaps;

constexpr size_t kUnits = 18; // by number: TIM1 to TIM17
constexpr size_t kChannels = 4;

struct TimerState {
    bool encoder = false;
    uint8_t pwm_channels = 0; ///< how many are open
    uint32_t freq_hz = 0;     ///< of its PWM channels
};

std::mutex g_mutex; // guards g_timers
std::array<TimerState, kUnits> g_timers{};
std::array<std::array<PwmOutput, kChannels>, kUnits> g_outputs{};
std::array<ShaftCounter, kUnits> g_counters{};

PwmOutput &outputOf(uint8_t unit, uint8_t channel) { return g_outputs.at(unit).at(channel - 1U); }

/// TIM2 and TIM5 count in 32 bits, the others in 16 (tim_units_h72x.cpp).
constexpr bool counter32(uint8_t unit) { return unit == 2U || unit == 5U; }

/// TIM1, TIM8 and TIM15 to TIM17 are on APB2 (tim_units_h72x.cpp).
constexpr uint32_t timerClockHz(uint8_t unit)
{
    const auto &clocks = target_stm32h723::kClockSummary;
    return unit == 1U || unit == 8U || unit >= 15U ? clocks.apb2_tim_hz : clocks.apb1_tim_hz;
}

/// The timers that the target reserves when it starts, before any module (stm32h723/app/main.cpp).
bool reserved(uint8_t unit)
{
    return std::ranges::any_of(board().reserved_units, [unit](const hw::ReservedUnit &r) {
        return r.peripheral == hw::PeripheralKind::Timer && r.unit == unit;
    });
}

} // namespace

const PwmOutput &stm32PwmOutput(uint8_t unit, uint8_t channel) { return outputOf(unit, channel); }

} // namespace vdev::models

using namespace vdev::models;

namespace stm32_gpio {

void setOutput(Pin pin, bool level, Speed /*speed*/) noexcept { write(pin, level); }
void write(Pin pin, bool level) noexcept { pinLevel(static_cast<uint8_t>(pin.port << 4U | pin.number)).store(level); }

} // namespace stm32_gpio

namespace stm32_tim {

// An open channel or counter has a register block; any address but 0 will do here.
constexpr uintptr_t kOpenBase = 1;

int32_t PwmChannel::open(uint8_t unit, uint8_t channel, PinAf pin, uint32_t freq_hz) noexcept
{
    const auto base = timeBaseFor(timerClockHz(unit), freq_hz, counter32(unit) ? 0xFFFF'FFFFU : 0xFFFFU);
    if (!base) { return kErrInvalidArg; }
    const std::lock_guard lock(g_mutex);
    TimerState &timer = g_timers.at(unit);
    PwmOutput &output = outputOf(unit, channel);
    if (reserved(unit) || timer.encoder || output.isOpen() ||
        (timer.pwm_channels > 0U && timer.freq_hz != freq_hz)) {
        return kErrBusy;
    }
    timer.freq_hz = freq_hz;
    ++timer.pwm_channels;
    m_base = kOpenBase;
    m_period = base->period();
    m_unit = unit;
    m_channel = channel;
    m_pin = pin.code;
    output.open(m_period);
    return kOk;
}

void PwmChannel::close() noexcept
{
    if (!isOpen()) { return; }
    const std::lock_guard lock(g_mutex);
    outputOf(m_unit, m_channel).close();
    --g_timers.at(m_unit).pwm_channels;
    m_base = 0;
}

void PwmChannel::setCompare(uint32_t compare) noexcept { outputOf(m_unit, m_channel).setCompare(compare); }
void PwmChannel::forceLow() noexcept { outputOf(m_unit, m_channel).setForced(true); }
void PwmChannel::releaseForce() noexcept { outputOf(m_unit, m_channel).setForced(false); }
void PwmChannel::writeAndRelease(uint32_t compare) noexcept
{
    setCompare(compare);
    releaseForce();
}

int32_t EncoderCounter::open(uint8_t unit, PinAf ch1, PinAf ch2, bool swapped, bool /*pullup*/,
                             uint16_t glitch_ns) noexcept
{
    {
        const std::lock_guard lock(g_mutex);
        TimerState &timer = g_timers.at(unit);
        if (reserved(unit) || timer.encoder || timer.pwm_channels > 0U) { return kErrBusy; }
        timer.encoder = true;
    }
    m_filter = inputFilterFor(timerClockHz(unit), glitch_ns);
    m_unit = unit;
    m_pins[0] = ch1.code;
    m_pins[1] = ch2.code;
    m_counter32 = counter32(unit);
    m_swapped = swapped;
    m_extender.reset(0);
    g_counters.at(unit).open({.unit = unit});
    m_base = kOpenBase;
    return kOk;
}

void EncoderCounter::close() noexcept
{
    if (!isOpen()) { return; }
    const std::lock_guard lock(g_mutex);
    g_timers.at(m_unit).encoder = false;
    m_base = 0;
}

int32_t EncoderCounter::read() noexcept
{
    // The timer counts B before A when A is on its channel 2.
    const int64_t turned = g_counters.at(m_unit).read();
    const auto cnt = static_cast<uint32_t>(m_swapped ? -turned : turned);
    const int32_t count = m_counter32 ? static_cast<int32_t>(cnt) : m_extender.update(static_cast<uint16_t>(cnt));
    return m_swapped ? static_cast<int32_t>(-int64_t{count}) : count;
}

} // namespace stm32_tim
