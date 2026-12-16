// STM32 TIM v2 PWM channels and encoder counters (see stm32_tim/timer.hpp).
// Register bits are from RM0468 (TIM1/TIM8 and TIM2..TIM5 register maps);
// tim_units_h72x.cpp checks them against the CMSIS names.
#include "stm32_tim/timer.hpp"

#include "stm32_gpio/gpio.hpp"
#include "stm32_tim/tim_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_tim {
namespace {

using namespace regs;

enum class Mode : uint8_t { None, Pwm, Encoder, Reserved };

struct UnitState {
    Mode mode = Mode::None;
    uint8_t channel_mask = 0; ///< bit n-1 for channel n
    uint32_t freq_hz = 0;
};

constexpr uint8_t kMaxUnitNumber = 31;
UnitState g_state[kMaxUnitNumber + 1]{};
uint32_t g_apb1_hz = 0;
uint32_t g_apb2_hz = 0;

class IrqMask {
public:
    IrqMask() noexcept : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask &) = delete;
    IrqMask &operator=(const IrqMask &) = delete;

private:
    uint32_t m_primask;
};

/// Read a register back, so the write before it has reached the peripheral.
void readBack(const volatile uint32_t &reg) noexcept
{
    const uint32_t value = reg;
    (void)value;
}

TIM_TypeDef &regsOf(uintptr_t base) noexcept { return *reinterpret_cast<TIM_TypeDef *>(base); }

volatile uint32_t &ccmrOf(TIM_TypeDef &tim, uint8_t channel) noexcept
{
    return channel <= 2U ? tim.CCMR1 : tim.CCMR2;
}

volatile uint32_t &ccrOf(TIM_TypeDef &tim, uint8_t channel) noexcept
{
    switch (channel) {
        case 1: return tim.CCR1;
        case 2: return tim.CCR2;
        case 3: return tim.CCR3;
        default: return tim.CCR4;
    }
}

void setOutputMode(TIM_TypeDef &tim, uint8_t channel, uint32_t mode) noexcept
{
    auto &ccmr = ccmrOf(tim, channel);
    ccmr = (ccmr & ~ocModeMask(channel)) | ocModeBits(channel, mode);
}

/// Enable the clock, reset the timer to its reset values and return it.
TIM_TypeDef &powerUp(const UnitInfo &info) noexcept
{
    volatile uint32_t &enable = info.bus == Bus::Apb1 ? RCC->APB1LENR : RCC->APB2ENR;
    volatile uint32_t &reset = info.bus == Bus::Apb1 ? RCC->APB1LRSTR : RCC->APB2RSTR;
    const uint32_t bit = 1U << info.enable_bit;
    enable = enable | bit;
    readBack(enable);
    reset = reset | bit;
    readBack(reset);
    reset = reset & ~bit;
    readBack(reset);
    return regsOf(info.base);
}

void powerDown(const UnitInfo &info) noexcept
{
    auto &tim = regsOf(info.base);
    tim.CR1 = 0;
    tim.SMCR = 0;
    tim.CCER = 0;
    if (info.main_output) { tim.BDTR = 0; }
    volatile uint32_t &enable = info.bus == Bus::Apb1 ? RCC->APB1LENR : RCC->APB2ENR;
    enable = enable & ~(1U << info.enable_bit);
}

constexpr uint32_t maxReload(const UnitInfo &info) noexcept { return info.counter32 ? 0xFFFF'FFFFU : 0xFFFFU; }

/// The largest compare a channel takes: the period (100 %), one count short
/// on a 16-bit timer whose ARR is 0xFFFF (CCR can't hold 0x10000).
constexpr uint32_t maxCompare(const UnitInfo &info, uint32_t period) noexcept
{
    return !info.counter32 && period > 0xFFFFU ? 0xFFFFU : period;
}

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    for (const auto &info : units()) {
        if (info.unit == unit) { return &info; }
    }
    return nullptr;
}

void setClocks(uint32_t apb1_timer_hz, uint32_t apb2_timer_hz) noexcept
{
    g_apb1_hz = apb1_timer_hz;
    g_apb2_hz = apb2_timer_hz;
}

uint32_t clockHz(const UnitInfo &unit) noexcept { return unit.bus == Bus::Apb1 ? g_apb1_hz : g_apb2_hz; }

void reserve(uint8_t unit) noexcept
{
    if (unit > kMaxUnitNumber) { return; }
    const IrqMask mask;
    if (g_state[unit].mode == Mode::None) { g_state[unit].mode = Mode::Reserved; }
}

// -- PwmChannel ---------------------------------------------------------------

int32_t PwmChannel::open(uint8_t unit, uint8_t channel, PinAf pin, uint32_t freq_hz) noexcept
{
    if (isOpen()) { return kErrInvalidArg; }
    const UnitInfo *info = findUnit(unit);
    const auto gpio_pin = stm32_gpio::fromCode(pin.code);
    if (info == nullptr || unit > kMaxUnitNumber || channel < 1U || channel > info->channels ||
        !stm32_gpio::isValid(gpio_pin) || pin.af > 15U) {
        return kErrInvalidArg;
    }
    const auto base = timeBaseFor(clockHz(*info), freq_hz, maxReload(*info));
    if (!base) { return kErrInvalidArg; }
    const uint8_t bit = static_cast<uint8_t>(1U << (channel - 1U));
    {
        const IrqMask mask;
        UnitState &state = g_state[unit];
        if (state.mode == Mode::Encoder || state.mode == Mode::Reserved || (state.channel_mask & bit) != 0U ||
            (state.mode == Mode::Pwm && state.freq_hz != freq_hz)) {
            return kErrBusy;
        }
        TIM_TypeDef *tim = &regsOf(info->base);
        if (state.mode == Mode::None) {
            tim = &powerUp(*info);
            tim->PSC = base->prescaler;
            tim->ARR = base->reload;
            tim->CR1 = kCr1Arpe;
            tim->EGR = kEgrUg; // load PSC and ARR
            tim->SR = 0;
            if (info->main_output) { tim->BDTR = kBdtrMoe; } // break inputs off, OSSR/OSSI 0
            tim->CR1 = kCr1Arpe | kCr1Cen;
            state.mode = Mode::Pwm;
            state.freq_hz = freq_hz;
        }
        state.channel_mask = static_cast<uint8_t>(state.channel_mask | bit);
        // Output, forced inactive, CCR preloaded; then enable it active high.
        auto &ccmr = ccmrOf(*tim, channel);
        ccmr = (ccmr & ~channelMask(channel)) | ocModeBits(channel, kOcForceInactive) | ocPreload(channel);
        ccrOf(*tim, channel) = 0;
        tim->CCER = (tim->CCER & ~ccerMask(channel)) | ccerEnable(channel);
    }
    stm32_gpio::setAlternate(gpio_pin, pin.af, stm32_gpio::Pull::None);
    m_base = info->base;
    m_period = base->period();
    m_max_compare = maxCompare(*info, m_period);
    m_unit = unit;
    m_channel = channel;
    m_pin = pin.code;
    return kOk;
}

void PwmChannel::close() noexcept
{
    if (!isOpen()) { return; }
    forceLow();
    stm32_gpio::setAnalog(stm32_gpio::fromCode(m_pin));
    const UnitInfo *info = findUnit(m_unit);
    {
        const IrqMask mask;
        auto &tim = regsOf(m_base);
        tim.CCER = tim.CCER & ~ccerMask(m_channel);
        UnitState &state = g_state[m_unit];
        state.channel_mask = static_cast<uint8_t>(state.channel_mask & ~(1U << (m_channel - 1U)));
        if (state.channel_mask == 0U) {
            if (info != nullptr) { powerDown(*info); }
            state = UnitState{};
        }
    }
    m_base = 0;
    m_period = 0;
    m_max_compare = 0;
}

void PwmChannel::setCompare(uint32_t compare) noexcept
{
    if (!isOpen()) { return; }
    ccrOf(regsOf(m_base), m_channel) = compare < m_max_compare ? compare : m_max_compare;
}

void PwmChannel::forceLow() noexcept
{
    if (!isOpen()) { return; }
    const IrqMask mask;
    setOutputMode(regsOf(m_base), m_channel, kOcForceInactive);
}

void PwmChannel::releaseForce() noexcept
{
    if (!isOpen()) { return; }
    const IrqMask mask;
    setOutputMode(regsOf(m_base), m_channel, kOcPwm1);
}

void PwmChannel::writeAndRelease(uint32_t compare) noexcept
{
    if (!isOpen()) { return; }
    const uint32_t value = compare < m_max_compare ? compare : m_max_compare;
    const IrqMask mask;
    auto &tim = regsOf(m_base);
    ccrOf(tim, m_channel) = value;
    setOutputMode(tim, m_channel, kOcPwm1);
}

// -- EncoderCounter -----------------------------------------------------------

int32_t EncoderCounter::open(uint8_t unit, PinAf ch1, PinAf ch2, bool swapped, bool pullup,
                             uint16_t glitch_ns) noexcept
{
    if (isOpen()) { return kErrInvalidArg; }
    const UnitInfo *info = findUnit(unit);
    const auto pin1 = stm32_gpio::fromCode(ch1.code);
    const auto pin2 = stm32_gpio::fromCode(ch2.code);
    if (info == nullptr || unit > kMaxUnitNumber || !info->encoder || !stm32_gpio::isValid(pin1) ||
        !stm32_gpio::isValid(pin2) || ch1.code == ch2.code || ch1.af > 15U || ch2.af > 15U) {
        return kErrInvalidArg;
    }
    const InputFilter filter = inputFilterFor(clockHz(*info), glitch_ns);
    {
        const IrqMask mask;
        UnitState &state = g_state[unit];
        if (state.mode != Mode::None) { return kErrBusy; }
        auto &tim = powerUp(*info);
        tim.CR1 = static_cast<uint32_t>(filter.ckd) << kCr1CkdPos;
        tim.PSC = 0;
        tim.ARR = maxReload(*info);
        // CC1 on TI1 and CC2 on TI2, both filtered; non-inverted, rising.
        tim.CCMR1 = icInputTi(1) | icFilter(1, filter.icf) | icInputTi(2) | icFilter(2, filter.icf);
        tim.CCER = 0;
        tim.SMCR = kSmsEncoderX4;
        tim.EGR = kEgrUg;
        tim.CNT = 0;
        tim.SR = 0;
        tim.CR1 = (static_cast<uint32_t>(filter.ckd) << kCr1CkdPos) | kCr1Cen;
        state.mode = Mode::Encoder;
    }
    const auto pull = pullup ? stm32_gpio::Pull::Up : stm32_gpio::Pull::None;
    stm32_gpio::setAlternate(pin1, ch1.af, pull);
    stm32_gpio::setAlternate(pin2, ch2.af, pull);
    m_base = info->base;
    m_filter = filter;
    m_unit = unit;
    m_pins[0] = ch1.code;
    m_pins[1] = ch2.code;
    m_counter32 = info->counter32;
    m_swapped = swapped;
    m_extender.reset(0);
    return kOk;
}

void EncoderCounter::close() noexcept
{
    if (!isOpen()) { return; }
    stm32_gpio::setAnalog(stm32_gpio::fromCode(m_pins[0]));
    stm32_gpio::setAnalog(stm32_gpio::fromCode(m_pins[1]));
    const UnitInfo *info = findUnit(m_unit);
    {
        const IrqMask mask;
        if (info != nullptr) { powerDown(*info); }
        g_state[m_unit] = UnitState{};
    }
    m_base = 0;
}

int32_t EncoderCounter::read() noexcept
{
    if (!isOpen()) { return 0; }
    const uint32_t raw = regsOf(m_base).CNT;
    const int32_t count =
        m_counter32 ? static_cast<int32_t>(raw) : m_extender.update(static_cast<uint16_t>(raw));
    // Negate in unsigned arithmetic, so INT32_MIN stays defined.
    return m_swapped ? static_cast<int32_t>(0U - static_cast<uint32_t>(count)) : count;
}

} // namespace stm32_tim
