// The STM32 GPIO helper and TIM driver on a register model
// (tests/stm32_h7_model): what each call writes, and what it leaves alone.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstring>
#include <cstdint>

#include "drivelink/hwcaps/drive.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "pin_drive/pin_drive.hpp"
#include "stm32_gpio/compensation.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_tim/tim_regs.hpp"
#include "stm32_tim/timer.hpp"
#include "stm32h7xx.h"

namespace {

using namespace stm32_tim;
using namespace stm32_tim::regs;

// TIM1 (advanced, APB2), TIM2 (32-bit), TIM3 (16-bit), TIM5 (reserved by the
// board), TIM12 (no encoder): the cases the H72x table covers.
auto &tims = h7_model::chip.tim;

uintptr_t addressOf(uint32_t &reg) { return reinterpret_cast<uintptr_t>(&reg); }

/// A unit on the model, with the H7's RCC registers for its bus.
UnitInfo unit(uint8_t number, TIM_TypeDef &tim, Bus bus, uint8_t bit, uint8_t channels, bool counter32,
              bool main_output, bool encoder)
{
    const bool apb1 = bus == Bus::Apb1;
    return {.unit = number,
            .base = reinterpret_cast<uintptr_t>(&tim),
            .bus = bus,
            .enable_bit = bit,
            .rcc_enable = addressOf(apb1 ? h7_model::chip.rcc.APB1LENR : h7_model::chip.rcc.APB2ENR),
            .rcc_reset = addressOf(apb1 ? h7_model::chip.rcc.APB1LRSTR : h7_model::chip.rcc.APB2RSTR),
            .channels = channels,
            .counter32 = counter32,
            .main_output = main_output,
            .encoder = encoder};
}

const std::array<UnitInfo, 5> &testUnits()
{
    static const std::array<UnitInfo, 5> table{{
        unit(1, tims[0], Bus::Apb2, 0, 4, false, true, true),
        unit(2, tims[1], Bus::Apb1, 0, 4, true, false, true),
        unit(3, tims[2], Bus::Apb1, 1, 4, false, false, true),
        unit(5, tims[4], Bus::Apb1, 3, 4, true, false, true),
        unit(12, tims[11], Bus::Apb1, 6, 2, false, false, false),
    }};
    return table;
}

TIM_TypeDef &tim1() { return tims[0]; }
TIM_TypeDef &tim2() { return tims[1]; }
TIM_TypeDef &tim3() { return tims[2]; }

constexpr uint8_t code(char port, uint8_t pin) { return static_cast<uint8_t>(((port - 'A') << 4) | pin); }
GPIO_TypeDef &gpio(char port) { return h7_model::chip.gpio[port - 'A']; }
uint32_t field2(uint32_t reg, uint8_t pin) { return (reg >> (2U * pin)) & 3U; }
uint32_t af(char port, uint8_t pin) { return (gpio(port).AFR[pin / 8U] >> (4U * (pin % 8U))) & 0xFU; }

constexpr uint32_t kClock = 240'000'000;

struct Fresh {
    h7_model::Session session;
    Fresh()
    {
        setClocks(kClock, kClock);
    }
};

} // namespace

std::span<const UnitInfo> stm32_tim::units() noexcept { return testUnits(); }

// -- GPIO ---------------------------------------------------------------------

TEST_CASE("stm32 gpio: a pin code names its port and pin")
{
    CHECK(stm32_gpio::fromCode(code('E', 9)).port == 4);
    CHECK(stm32_gpio::fromCode(code('E', 9)).number == 9);
    CHECK(stm32_gpio::isValid(stm32_gpio::fromCode(code('K', 15))));
    CHECK_FALSE(stm32_gpio::isValid(stm32_gpio::fromCode(0xB0)));
}

TEST_CASE("stm32 gpio: alternate function setup touches only its pin")
{
    const Fresh fresh;
    gpio('B').MODER = 0xFFFF'FFFFU;
    gpio('B').AFR[1] = 0x1234'5678U;
    stm32_gpio::setAlternate(stm32_gpio::fromCode(code('B', 10)), 1, stm32_gpio::Pull::Up);
    CHECK((h7_model::chip.rcc.AHB4ENR & (1U << 1)) != 0);
    CHECK(field2(gpio('B').MODER, 10) == 2);
    CHECK((gpio('B').MODER | (3U << 20)) == 0xFFFF'FFFFU);
    CHECK(af('B', 10) == 1);
    CHECK((gpio('B').AFR[1] & ~(0xFU << 8)) == (0x1234'5678U & ~(0xFU << 8)));
    CHECK(field2(gpio('B').PUPDR, 10) == 1);
    CHECK(irq_shim::state.primask == 0);
    CHECK(irq_shim::state.masked_sections >= 1);
}

TEST_CASE("stm32 gpio: an output gets its level before its mode, and analog releases it")
{
    const Fresh fresh;
    const auto pin = stm32_gpio::fromCode(code('D', 3));
    stm32_gpio::setOutput(pin, true);
    CHECK(gpio('D').BSRR.value == (1U << 3));
    CHECK(field2(gpio('D').MODER, 3) == 1);
    stm32_gpio::write(pin, false);
    CHECK(gpio('D').BSRR.value == (1U << 19));
    stm32_gpio::setAnalog(pin);
    CHECK(field2(gpio('D').MODER, 3) == 3);
    CHECK(field2(gpio('D').PUPDR, 3) == 0);
}

TEST_CASE("stm32 gpio: a speed change touches only its pin's speed (pin_drive P2)")
{
    const Fresh fresh;
    h7_model::chip.rcc.AHB4ENR = 1U; // setSpeed() is for a pin that is set up already
    for (uint32_t *reg : {&gpio('A').MODER, &gpio('A').OTYPER, &gpio('A').PUPDR, &gpio('A').AFR[0]}) {
        *reg = 0x5A5A'5A5AU;
    }
    gpio('A').OSPEEDR = 0xFFFF'FFFFU;
    const GPIO_TypeDef before = gpio('A');
    const auto pin = stm32_gpio::fromCode(code('A', 5));
    for (const auto speed : {stm32_gpio::Speed::Low, stm32_gpio::Speed::Medium, stm32_gpio::Speed::High,
                             stm32_gpio::Speed::VeryHigh}) {
        stm32_gpio::setSpeed(pin, speed);
        CHECK(gpio('A').OSPEEDR == (0xFFFF'F3FFU | (static_cast<uint32_t>(speed) << 10)));
    }
    CHECK(gpio('A').MODER == before.MODER);
    CHECK(gpio('A').OTYPER == before.OTYPER);
    CHECK(gpio('A').PUPDR == before.PUPDR);
    CHECK(gpio('A').AFR[0] == before.AFR[0]);
    CHECK(gpio('A').BSRR.value == 0);
    CHECK(irq_shim::state.masked_sections == 4);
    CHECK(irq_shim::state.primask == 0);
}

TEST_CASE("stm32h7 compensation cell: CSI, the SYSCFG clock, then EN alone (pin_drive P2)")
{
    const Fresh fresh;
    h7_model::chip.rcc.CR = 0x0000'4031U;
    h7_model::chip.rcc.APB4ENR = 0x0001'0000U;
    for (int i = 0; i < 2; ++i) { // the second call changes nothing
        stm32_gpio::enableCompensation();
        CHECK(h7_model::chip.rcc.CR == (0x0000'4031U | RCC_CR_CSION));
        CHECK(h7_model::chip.rcc.APB4ENR == (0x0001'0000U | RCC_APB4ENR_SYSCFGEN));
        CHECK(h7_model::chip.syscfg.CCCSR == SYSCFG_CCCSR_EN);
    }
    CHECK(irq_shim::state.primask == 0);
    // Whatever set them, HSLV and CS end at 0.
    h7_model::chip.syscfg.CCCSR = SYSCFG_CCCSR_HSLV | SYSCFG_CCCSR_CS;
    stm32_gpio::enableCompensation();
    CHECK(h7_model::chip.syscfg.CCCSR == SYSCFG_CCCSR_EN);
}

TEST_CASE("stm32 pin drive: a level sets its pin's speed, and only a level that needs the cell turns it on (pin_drive P2)")
{
    namespace hw = drivelink::hwcaps;
    using hw::DriveLevel;
    stm32_module_adapters::setMcu(hw::kMcuStm32h723vgtx);
    struct Case {
        DriveLevel level;
        uint32_t speed;
        bool cell;
    };
    for (const Case &c : {Case{DriveLevel::Low, 0, false}, Case{DriveLevel::Medium, 1, false},
                          Case{DriveLevel::High, 2, true}, Case{DriveLevel::VeryHigh, 3, true}}) {
        const Fresh fresh;
        h7_model::chip.rcc.AHB4ENR = 1U << 1; // the pin is set up already
        gpio('B').OSPEEDR = c.speed == 0 ? 0xFFFF'FFFFU : 0U;
        const hw::DriveLevelDesc *level = hw::findDriveLevel(hw::kMcuStm32h723vgtx, c.level);
        REQUIRE(level != nullptr);
        CHECK(pin_drive::set(code('B', 13), *level) == core_os::kOk);
        CHECK(gpio('B').OSPEEDR == (c.speed == 0 ? ~(3U << 26) : c.speed << 26));
        CHECK(h7_model::chip.syscfg.CCCSR == (c.cell ? SYSCFG_CCCSR_EN : 0U));
        CHECK(h7_model::chip.rcc.CR == (c.cell ? RCC_CR_CSION : 0U));

        // Refused before any write: a code that is no pin, and a value OSPEEDR can't hold.
        const auto sections = irq_shim::state.masked_sections;
        CHECK(pin_drive::set(0xB0, *level) != core_os::kOk);
        hw::DriveLevelDesc bad = *level;
        bad.register_value = 4;
        CHECK(pin_drive::set(code('B', 13), bad) != core_os::kOk);
        CHECK(irq_shim::state.masked_sections == sections);
    }
}

TEST_CASE("stm32 pins: a bus pin gets the alternate function of its unit, a timer pin its channel too")
{
    namespace hw = drivelink::hwcaps;
    using hw::PeripheralKind;
    using hw::PinFunction;
    using stm32_module_adapters::AltPin;
    stm32_module_adapters::setMcu(hw::kMcuStm32h723vgtx);

    std::array<AltPin, 2> i2c{{{code('B', 9), PinFunction::I2cSda}, {code('B', 8), PinFunction::I2cScl}}};
    CHECK(stm32_module_adapters::findAltFunctions(PeripheralKind::I2c, 1, i2c));
    CHECK(i2c[0].af == 4);
    CHECK(i2c[1].af == 4);
    std::array<AltPin, 3> spi{
        {{code('B', 13), PinFunction::SpiSclk}, {code('B', 15), PinFunction::SpiMosi}, {code('B', 14), PinFunction::SpiMiso}}};
    CHECK(stm32_module_adapters::findAltFunctions(PeripheralKind::Spi, 2, spi));
    for (const AltPin &pin : spi) { CHECK(pin.af == 5); }

    // One pin without the mapping refuses them all: another unit, a swapped pair, no such pin.
    CHECK_FALSE(stm32_module_adapters::findAltFunctions(PeripheralKind::I2c, 2, i2c));
    CHECK_FALSE(stm32_module_adapters::findAltFunctions(PeripheralKind::I2c, hw::kNoUnit, i2c));
    std::array<AltPin, 2> swapped{{{code('B', 9), PinFunction::I2cSda}, {code('B', 9), PinFunction::I2cScl}}};
    CHECK_FALSE(stm32_module_adapters::findAltFunctions(PeripheralKind::I2c, 1, swapped));
    std::array<AltPin, 1> no_pin{{{0xFF, PinFunction::I2cSda}}};
    CHECK_FALSE(stm32_module_adapters::findAltFunctions(PeripheralKind::I2c, 1, no_pin));

    stm32_module_adapters::TimerPin timer;
    REQUIRE(stm32_module_adapters::findTimerPin(code('A', 6), PinFunction::MotorPwm, 3, timer));
    CHECK(timer.channel == 1);
    CHECK(timer.af == 2);
    CHECK_FALSE(stm32_module_adapters::findTimerPin(code('A', 6), PinFunction::MotorPwm, 4, timer));
    CHECK_FALSE(stm32_module_adapters::findTimerPin(code('A', 6), PinFunction::MotorPwm, hw::kNoUnit, timer));
    CHECK(timer.channel == 1); // a refusal leaves it
}

TEST_CASE("stm32 gpio: an I2C pin is open-drain AF with its pull and speed (M11)")
{
    const Fresh fresh;
    gpio('B').OTYPER = 0x0000'0001U;
    gpio('B').OSPEEDR = 0xFFFF'FFFFU;
    stm32_gpio::setAlternate(stm32_gpio::fromCode(code('B', 9)), 4, stm32_gpio::Pull::Up,
                             stm32_gpio::Drive::OpenDrain, stm32_gpio::Speed::Low);
    CHECK(gpio('B').OTYPER == ((1U << 9) | 1U));
    CHECK(field2(gpio('B').OSPEEDR, 9) == 0);
    CHECK((gpio('B').OSPEEDR | (3U << 18)) == 0xFFFF'FFFFU);
    CHECK(field2(gpio('B').PUPDR, 9) == 1);
    CHECK(field2(gpio('B').MODER, 9) == 2);
    CHECK(af('B', 9) == 4);

    // An SPI pin: push-pull at high speed, clearing a stale open-drain bit.
    gpio('B').OTYPER = 0xFFFF'FFFFU;
    stm32_gpio::setAlternate(stm32_gpio::fromCode(code('B', 13)), 5, stm32_gpio::Pull::None,
                             stm32_gpio::Drive::PushPull, stm32_gpio::Speed::High);
    CHECK(gpio('B').OTYPER == ~(1U << 13));
    CHECK(field2(gpio('B').OSPEEDR, 13) == 2);
    CHECK(af('B', 13) == 5);

    // The defaults keep the M10a behaviour: push-pull, medium speed.
    stm32_gpio::setAlternate(stm32_gpio::fromCode(code('B', 10)), 1, stm32_gpio::Pull::None);
    CHECK((gpio('B').OTYPER & (1U << 10)) == 0);
    CHECK(field2(gpio('B').OSPEEDR, 10) == 1);
    CHECK(irq_shim::state.primask == 0);
}

TEST_CASE("stm32 gpio: an open-drain output is released before its mode changes, and reads IDR")
{
    const Fresh fresh;
    const auto pin = stm32_gpio::fromCode(code('D', 10));
    stm32_gpio::setOpenDrain(pin, true);
    CHECK(gpio('D').BSRR.value == (1U << 10));
    CHECK((gpio('D').OTYPER & (1U << 10)) != 0);
    CHECK(field2(gpio('D').MODER, 10) == 1);
    CHECK(field2(gpio('D').PUPDR, 10) == 0);
    stm32_gpio::write(pin, false);
    CHECK(gpio('D').BSRR.value == (1U << 26));

    gpio('D').IDR = 1U << 10;
    CHECK(stm32_gpio::read(pin));
    gpio('D').IDR = ~(1U << 10);
    CHECK_FALSE(stm32_gpio::read(pin));
    CHECK_FALSE(stm32_gpio::read(stm32_gpio::fromCode(0xB0)));

    // A push-pull output takes its speed and clears the open-drain bit.
    stm32_gpio::setOutput(pin, true, stm32_gpio::Speed::High);
    CHECK((gpio('D').OTYPER & (1U << 10)) == 0);
    CHECK(field2(gpio('D').OSPEEDR, 10) == 2);

    stm32_gpio::setOpenDrain(stm32_gpio::fromCode(code('B', 8)), false, stm32_gpio::Pull::Up);
    CHECK(gpio('B').BSRR.value == (1U << 24));
    CHECK(field2(gpio('B').PUPDR, 8) == 1);
    CHECK(irq_shim::state.primask == 0);
}

// -- PWM ----------------------------------------------------------------------

TEST_CASE("stm32 tim: a PWM channel opens forced low, then hands the pin over")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(3, 2, {code('B', 5), 2}, 25'000) == kOk);
    CHECK(channel.period() == 9'600);
    CHECK(tim3().PSC.value == 0);
    CHECK(tim3().ARR.value == 9'599);
    CHECK((tim3().CR1.value & (kCr1Cen | kCr1Arpe)) == (kCr1Cen | kCr1Arpe));
    CHECK((tim3().CCMR1 & ocModeMask(2)) == ocModeBits(2, kOcForceInactive));
    CHECK((tim3().CCMR1 & ocPreload(2)) != 0);
    CHECK(tim3().CCER.value == ccerEnable(2));
    CHECK(tim3().CR2.value == 0); // CCPC off: OCxM never preloaded
    CHECK((h7_model::chip.rcc.APB1LENR & (1U << 1)) != 0);
    CHECK(field2(gpio('B').MODER, 5) == 2);
    CHECK(af('B', 5) == 2);
    channel.close();
    CHECK(field2(gpio('B').MODER, 5) == 3);
    CHECK(tim3().CR1.value == 0);
    CHECK(tim3().CCER.value == 0);
    CHECK((h7_model::chip.rcc.APB1LENR & (1U << 1)) == 0);
}

TEST_CASE("stm32 tim: setCompare writes only CCRx, so a force holds")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(3, 1, {code('A', 6), 2}, 25'000) == kOk);
    const TIM_TypeDef before = tim3();
    channel.setCompare(4'800);
    TIM_TypeDef expected = before;
    expected.CCR1 = 4'800;
    CHECK(std::memcmp(&tim3(), &expected, sizeof(TIM_TypeDef)) == 0);
    CHECK((tim3().CCMR1 & ocModeMask(1)) == ocModeBits(1, kOcForceInactive));
    channel.setCompare(1'000'000);
    CHECK(tim3().CCR1 == 9'600); // clamped to 100 %
}

TEST_CASE("stm32 tim: a force or release changes only its own channel, masked")
{
    const Fresh fresh;
    PwmChannel a;
    PwmChannel b;
    REQUIRE(a.open(3, 1, {code('A', 6), 2}, 25'000) == kOk);
    REQUIRE(b.open(3, 2, {code('A', 7), 2}, 25'000) == kOk);
    a.releaseForce();
    b.releaseForce();
    const uint32_t ccmr = tim3().CCMR1;
    const unsigned sections = irq_shim::state.masked_sections;
    a.forceLow();
    CHECK(irq_shim::state.masked_sections == sections + 1);
    CHECK((tim3().CCMR1 & ocModeMask(1)) == ocModeBits(1, kOcForceInactive));
    CHECK((tim3().CCMR1 & ~ocModeMask(1)) == (ccmr & ~ocModeMask(1)));
    b.forceLow();
    a.releaseForce();
    CHECK((tim3().CCMR1 & ocModeMask(1)) == ocModeBits(1, kOcPwm1));
    CHECK((tim3().CCMR1 & ocModeMask(2)) == ocModeBits(2, kOcForceInactive));
    CHECK(irq_shim::state.primask == 0);
}

TEST_CASE("stm32 tim: writeAndRelease sets the compare and PWM mode in one masked step")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(3, 4, {code('B', 1), 2}, 50) == kOk);
    const unsigned sections = irq_shim::state.masked_sections;
    channel.writeAndRelease(1'234);
    CHECK(irq_shim::state.masked_sections == sections + 1);
    CHECK(tim3().CCR4 == 1'234);
    CHECK((tim3().CCMR2 & ocModeMask(4)) == ocModeBits(4, kOcPwm1));
}

TEST_CASE("stm32 tim: channels share a timer at one frequency; the last one stops it")
{
    const Fresh fresh;
    PwmChannel a;
    PwmChannel b;
    PwmChannel c;
    REQUIRE(a.open(3, 1, {code('A', 6), 2}, 25'000) == kOk);
    CHECK(b.open(3, 1, {code('A', 7), 2}, 25'000) == kErrBusy);   // channel taken
    CHECK(b.open(3, 2, {code('A', 7), 2}, 20'000) == kErrBusy);   // other frequency
    REQUIRE(b.open(3, 2, {code('A', 7), 2}, 25'000) == kOk);
    CHECK(c.open(3, 5, {code('B', 0), 2}, 25'000) == kErrInvalidArg); // no CH5
    a.close();
    CHECK((tim3().CR1.value & kCr1Cen) != 0);
    CHECK(tim3().CCER.value == ccerEnable(2));
    b.close();
    CHECK(tim3().CR1.value == 0);
    REQUIRE(c.open(3, 1, {code('A', 6), 2}, 20'000) == kOk); // free again
}

TEST_CASE("stm32 tim: an advanced timer gets MOE at start, break off")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(1, 1, {code('E', 9), 1}, 25'000) == kOk);
    CHECK(tim1().BDTR.value == kBdtrMoe);
    CHECK(tim1().CR2.value == 0);
    CHECK((h7_model::chip.rcc.APB2ENR & 1U) != 0);
    channel.forceLow();
    CHECK(tim1().BDTR.value == kBdtrMoe); // the force never touches MOE
    channel.close();
    CHECK(tim1().BDTR.value == 0);
}

TEST_CASE("stm32 tim: bad frequencies, units and reserved timers are refused")
{
    const Fresh fresh;
    PwmChannel channel;
    CHECK(channel.open(4, 1, {code('D', 12), 2}, 25'000) == kErrInvalidArg); // not in the table
    CHECK(channel.open(3, 1, {code('A', 6), 2}, 0) == kErrInvalidArg);
    CHECK(channel.open(3, 1, {0xFF, 2}, 25'000) == kErrInvalidArg);
    CHECK(channel.open(3, 1, {code('A', 6), 16}, 25'000) == kErrInvalidArg);
    reserve(5);
    CHECK(channel.open(5, 1, {code('A', 0), 2}, 25'000) == kErrBusy);
    EncoderCounter encoder;
    CHECK(encoder.open(5, {code('A', 0), 2}, {code('A', 1), 2}, false, false, 0) == kErrBusy);
    CHECK_FALSE(channel.isOpen());
}

TEST_CASE("stm32 tim: a 50 Hz servo period on a 16-bit timer uses the prescaler")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(3, 1, {code('A', 6), 2}, 50) == kOk);
    CHECK(tim3().PSC.value == 73);
    CHECK(tim3().ARR.value == 64'864);
    CHECK(channel.period() == 64'865);
}

// -- Encoder ------------------------------------------------------------------

TEST_CASE("stm32 tim: an encoder sets x4 mode, the filter and the pulls")
{
    const Fresh fresh;
    EncoderCounter encoder;
    REQUIRE(encoder.open(2, {code('A', 0), 1}, {code('A', 1), 1}, false, true, 1'000) == kOk);
    CHECK(tim2().SMCR.value == kSmsEncoderX4);
    CHECK(tim2().ARR.value == 0xFFFF'FFFFU);
    // 1 us: fDTS/32 with N = 5 at CKD /2 (multi_controller/D-156).
    CHECK(tim2().CCMR1 == (icInputTi(1) | icFilter(1, 13) | icInputTi(2) | icFilter(2, 13)));
    CHECK(((tim2().CR1.value >> kCr1CkdPos) & 3U) == 1);
    CHECK((tim2().CR1.value & kCr1Cen) != 0);
    // Encoder mode starts at 0, after the pins have settled.
    CHECK(tim2().CNT.value == 0);
    CHECK(encoder.read() == 0);
    CHECK(tim2().CCER.value == 0);
    CHECK(encoder.filter().applied_ns == 1'066);
    CHECK(field2(gpio('A').PUPDR, 0) == 1);
    CHECK(field2(gpio('A').PUPDR, 1) == 1);
    CHECK(af('A', 0) == 1);
    tim2().CNT.value = 0xFFFF'FFFEU;
    CHECK(encoder.read() == -2);
    encoder.close();
    CHECK(tim2().CR1.value == 0);
    CHECK(tim2().SMCR.value == 0);
    CHECK(field2(gpio('A').MODER, 0) == 3);
}

TEST_CASE("stm32 tim: an encoder's inputs settle to their pull-ups before it counts (HD-11)")
{
    const Fresh fresh;
    EncoderCounter wide;
    EncoderCounter narrow;
    REQUIRE(wide.open(2, {code('A', 0), 1}, {code('A', 1), 1}, false, true, 1'000) == kOk);
    REQUIRE(narrow.open(3, {code('A', 6), 2}, {code('A', 7), 2}, false, true, 10'000) == kOk); // the longest filter
    CHECK(wide.read() == 0);
    CHECK(narrow.read() == 0);
    h7_model::advance(100); // every edge that was still on its way
    CHECK(wide.read() == 0);
    CHECK(narrow.read() == 0);
}

TEST_CASE("stm32 tim: a capped filter is reported, and the encoder still opens")
{
    const Fresh fresh;
    EncoderCounter encoder;
    REQUIRE(encoder.open(3, {code('A', 6), 2}, {code('A', 7), 2}, false, false, 10'000) == kOk);
    CHECK(encoder.filter().capped);
    CHECK(encoder.filter().applied_ns == 3'733);
    CHECK(((tim3().CR1.value >> kCr1CkdPos) & 3U) == 2);
}

TEST_CASE("stm32 tim: a 16-bit encoder extends across wraps and A on CH2 negates")
{
    const Fresh fresh;
    EncoderCounter encoder;
    REQUIRE(encoder.open(3, {code('A', 6), 2}, {code('A', 7), 2}, true, false, 0) == kOk);
    CHECK(tim3().CCMR1 == (icInputTi(1) | icInputTi(2)));
    tim3().CNT.value = 30'000;
    CHECK(encoder.read() == -30'000);
    tim3().CNT.value = 60'000;
    CHECK(encoder.read() == -60'000);
    tim3().CNT.value = 24'464; // 30,000 more, across the wrap
    CHECK(encoder.read() == -90'000);
}

TEST_CASE("stm32 tim: an encoder owns its timer")
{
    const Fresh fresh;
    EncoderCounter encoder;
    EncoderCounter other;
    PwmChannel channel;
    REQUIRE(encoder.open(3, {code('A', 6), 2}, {code('A', 7), 2}, false, false, 0) == kOk);
    CHECK(other.open(3, {code('B', 4), 2}, {code('B', 5), 2}, false, false, 0) == kErrBusy);
    CHECK(channel.open(3, 3, {code('B', 0), 2}, 25'000) == kErrBusy);
    CHECK(other.open(12, {code('B', 14), 2}, {code('B', 15), 2}, false, false, 0) == kErrInvalidArg);
    CHECK(other.open(2, {code('A', 0), 1}, {code('A', 0), 1}, false, false, 0) == kErrInvalidArg);
    encoder.close();
    REQUIRE(channel.open(3, 3, {code('B', 0), 2}, 25'000) == kOk);
    CHECK(encoder.open(3, {code('A', 6), 2}, {code('A', 7), 2}, false, false, 0) == kErrBusy);
}
