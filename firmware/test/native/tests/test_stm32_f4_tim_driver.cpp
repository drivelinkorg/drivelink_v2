// The STM32 GPIO helper and TIM driver on the F4 register layout
// (tests/stm32_f4_model: ST's stm32f411xe.h, with timers that hold the driver to RM0383): the port
// clocks in AHB1ENR, and each timer's clock and reset in the RCC registers its
// unit-table entry names.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstdint>
#include <cstring>

#include "stm32_device.h"
#include "stm32_gpio/compensation.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_tim/tim_regs.hpp"
#include "stm32_tim/timer.hpp"

namespace f4_shim {
GPIO_TypeDef gpio[kPorts];
RCC_TypeDef rcc;
SYSCFG_TypeDef syscfg;
uint32_t primask = 0;
unsigned masked_sections = 0; ///< disableIrq() calls with the mask clear
void disableIrq()
{
    if (primask == 0) { ++masked_sections; }
    primask = 1;
}
} // namespace f4_shim

namespace {

using namespace stm32_tim;
using namespace stm32_tim::regs;

// TIM1 (advanced, APB2), TIM2 (32-bit, APB1), TIM3 (16-bit, APB1) and TIM9
// (APB2, no encoder), with the F411's RCC bits.
auto &tims = f4_model::chip.tim;

uintptr_t addressOf(volatile uint32_t &reg) { return reinterpret_cast<uintptr_t>(&reg); }

UnitInfo unit(uint8_t number, TIM_TypeDef &tim, Bus bus, uint8_t bit, uint8_t channels, bool counter32,
              bool main_output, bool encoder)
{
    const bool apb1 = bus == Bus::Apb1;
    return {.unit = number,
            .base = reinterpret_cast<uintptr_t>(&tim),
            .bus = bus,
            .enable_bit = bit,
            .rcc_enable = addressOf(apb1 ? f4_shim::rcc.APB1ENR : f4_shim::rcc.APB2ENR),
            .rcc_reset = addressOf(apb1 ? f4_shim::rcc.APB1RSTR : f4_shim::rcc.APB2RSTR),
            .channels = channels,
            .counter32 = counter32,
            .main_output = main_output,
            .encoder = encoder};
}

const std::array<UnitInfo, 4> &testUnits()
{
    static const std::array<UnitInfo, 4> table{{
        unit(1, tims[0], Bus::Apb2, RCC_APB2ENR_TIM1EN_Pos, 4, false, true, true),
        unit(2, tims[1], Bus::Apb1, RCC_APB1ENR_TIM2EN_Pos, 4, true, false, true),
        unit(3, tims[2], Bus::Apb1, RCC_APB1ENR_TIM3EN_Pos, 4, false, false, true),
        unit(9, tims[8], Bus::Apb2, RCC_APB2ENR_TIM9EN_Pos, 2, false, false, false),
    }};
    return table;
}

TIM_TypeDef &tim1() { return tims[0]; }
TIM_TypeDef &tim2() { return tims[1]; }
TIM_TypeDef &tim3() { return tims[2]; }

constexpr uint8_t code(char port, uint8_t pin) { return static_cast<uint8_t>(((port - 'A') << 4) | pin); }
GPIO_TypeDef &gpio(char port) { return f4_shim::gpio[port - 'A']; }
uint32_t field2(uint32_t reg, uint8_t pin) { return (reg >> (2U * pin)) & 3U; }
uint32_t af(char port, uint8_t pin) { return (gpio(port).AFR[pin / 8U] >> (4U * (pin % 8U))) & 0xFU; }

constexpr uint32_t kApb1TimerHz = 96'000'000; // the F411's 96 MHz plan: APB1 /2, timers x2
constexpr uint32_t kApb2TimerHz = 96'000'000;

template <typename T> void clear(T &regs) { std::memset(const_cast<void *>(static_cast<const volatile void *>(&regs)), 0, sizeof regs); }

struct Fresh {
    f4_model::Session session;
    Fresh()
    {
        for (auto &port : f4_shim::gpio) { clear(port); }
        clear(f4_shim::rcc);
        clear(f4_shim::syscfg);
        f4_shim::primask = 0;
        f4_shim::masked_sections = 0;
        setClocks(kApb1TimerHz, kApb2TimerHz);
    }
};

} // namespace

std::span<const UnitInfo> stm32_tim::units() noexcept { return testUnits(); }

TEST_CASE("stm32 f4 compensation cell: the SYSCFG clock and CMP_PD (pin_drive P2)")
{
    const Fresh fresh;
    f4_shim::rcc.APB2ENR = RCC_APB2ENR_TIM1EN;
    for (int i = 0; i < 2; ++i) { // the second call changes nothing
        stm32_gpio::enableCompensation();
        CHECK(f4_shim::rcc.APB2ENR == (RCC_APB2ENR_TIM1EN | RCC_APB2ENR_SYSCFGEN));
        CHECK(f4_shim::rcc.CR == 0);
        CHECK(f4_shim::syscfg.CMPCR == SYSCFG_CMPCR_CMP_PD);
    }
    CHECK(f4_shim::primask == 0);
}

TEST_CASE("stm32 f4 gpio: a port's clock is its bit in AHB1ENR")
{
    const Fresh fresh;
    f4_shim::rcc.AHB1ENR = 1U << 21; // DMA1EN stays
    stm32_gpio::setAlternate(stm32_gpio::fromCode(code('B', 10)), 1, stm32_gpio::Pull::Up);
    CHECK(f4_shim::rcc.AHB1ENR == ((1U << 21) | RCC_AHB1ENR_GPIOBEN));
    CHECK(field2(gpio('B').MODER, 10) == 2);
    CHECK(af('B', 10) == 1);
    CHECK(field2(gpio('B').PUPDR, 10) == 1);
    CHECK(f4_shim::primask == 0);
    CHECK(f4_shim::masked_sections >= 1);

    stm32_gpio::setOutput(stm32_gpio::fromCode(code('C', 13)), true);
    CHECK((f4_shim::rcc.AHB1ENR & RCC_AHB1ENR_GPIOCEN) != 0);
    CHECK(gpio('C').BSRR == (1U << 13));
    CHECK(field2(gpio('C').MODER, 13) == 1);

    stm32_gpio::enablePort(stm32_gpio::fromCode(code('H', 0)));
    CHECK((f4_shim::rcc.AHB1ENR & RCC_AHB1ENR_GPIOHEN) != 0);
}

TEST_CASE("stm32 f4 tim: a PWM channel enables its timer in APB1ENR and leaves its reset released")
{
    const Fresh fresh;
    f4_shim::rcc.APB1RSTR = 1U << 17; // USART2RST is not the driver's
    PwmChannel channel;
    REQUIRE(channel.open(3, 2, {code('B', 5), 2}, 25'000) == kOk);
    CHECK(f4_shim::rcc.APB1ENR == RCC_APB1ENR_TIM3EN);
    CHECK(f4_shim::rcc.APB1RSTR == (1U << 17));
    CHECK(f4_shim::rcc.APB2ENR == 0);
    CHECK(channel.period() == 3'840);
    CHECK(tim3().ARR.value == 3'839);
    CHECK((tim3().CCMR1 & ocModeMask(2)) == ocModeBits(2, kOcForceInactive));
    CHECK((tim3().CCMR1 & (1U << 24)) == 0); // OC2M[3] is reserved on the F4
    CHECK(af('B', 5) == 2);
    channel.close();
    CHECK(f4_shim::rcc.APB1ENR == 0);
}

TEST_CASE("stm32 f4 tim: TIM1 runs from APB2ENR with MOE, TIM9 has no encoder")
{
    const Fresh fresh;
    PwmChannel channel;
    REQUIRE(channel.open(1, 1, {code('A', 8), 1}, 25'000) == kOk);
    CHECK(f4_shim::rcc.APB2ENR == RCC_APB2ENR_TIM1EN);
    CHECK(f4_shim::rcc.APB1ENR == 0);
    CHECK(tim1().BDTR.value == kBdtrMoe);
    channel.close();
    CHECK(f4_shim::rcc.APB2ENR == 0);

    EncoderCounter encoder;
    CHECK(encoder.open(9, {code('A', 2), 3}, {code('A', 3), 3}, false, false, 0) == kErrInvalidArg);
    CHECK(f4_shim::rcc.APB2ENR == 0);
}

TEST_CASE("stm32 f4 tim: a 32-bit TIM2 encoder counts on its full counter")
{
    const Fresh fresh;
    EncoderCounter encoder;
    REQUIRE(encoder.open(2, {code('A', 0), 1}, {code('A', 1), 1}, false, true, 0) == kOk);
    CHECK(f4_shim::rcc.APB1ENR == RCC_APB1ENR_TIM2EN);
    CHECK(tim2().ARR.value == 0xFFFF'FFFFU);
    CHECK((tim2().SMCR.value & TIM_SMCR_SMS) == kSmsEncoderX4);
    CHECK(field2(gpio('A').PUPDR, 0) == 1);
    encoder.close();
    CHECK(f4_shim::rcc.APB1ENR == 0);
}
