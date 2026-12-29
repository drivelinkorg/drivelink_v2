// The H723 register model's own cases: each hardware rule broken and kept on the
// bare registers (tests/stm32_h7_model/rules.hpp), so that a rule that no
// longer sees a breach fails here and not silently in a driver's test.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cstdint>

#include "rules.hpp"
#include "stm32h7xx.h"

namespace {

using h7_model::chip;
using hw_rules::take;
namespace rules = h7_model::rules;

constexpr uint32_t bit(unsigned n) { return 1U << n; }

// SPI2 on DMA1 streams 2 (RX) and 3 (TX), as the H72x table has it.
constexpr uint32_t kSpe = bit(0);
constexpr uint32_t kRxDma = bit(14);
constexpr uint32_t kTxDma = bit(15);
constexpr uint32_t kEn = bit(0);
SPI_TypeDef &spi2 = chip.spi[1];
DMA_Stream_TypeDef &rx = chip.stream[2];
DMA_Stream_TypeDef &tx = chip.stream[3];

struct SpiOn {
    h7_model::Session session;
    SpiOn()
    {
        chip.rcc.APB1LENR = bit(14);
        chip.rcc.AHB1ENR = bit(0);
        chip.dmamux[2].CCR = 39;
        chip.dmamux[3].CCR = 40;
    }
};

struct I2cOn {
    h7_model::Session session;
    I2C_TypeDef &i2c = chip.i2c[0];
    I2cOn()
    {
        chip.rcc.APB1LENR = bit(21);
        i2c.CR1 = bit(0); // PE
    }
};

struct Tim3On {
    h7_model::Session session;
    TIM_TypeDef &tim = chip.tim[2];
    Tim3On() { chip.rcc.APB1LENR = bit(1); }
};

/// PA6 and PA7 to TIM3 with their pull-ups.
void connectEncoderPins()
{
    chip.rcc.AHB4ENR |= bit(0);
    GPIO_TypeDef &gpio = chip.gpio[0];
    gpio.PUPDR = bit(12) | bit(14);
    gpio.AFR[0] = (2U << 24U) | (2U << 28U);
    gpio.MODER = (gpio.MODER & ~(0xFU << 12U)) | (0xAU << 12U);
    h7_model::sync();
}

/// Encoder mode 3 on both inputs, unfiltered, counting from 0.
void startEncoder(TIM_TypeDef &tim)
{
    tim.CCMR1 = bit(0) | bit(8);
    tim.SMCR = 3;
    tim.EGR = 1;
    tim.CNT = 0;
    tim.CR1 = 1;
}

} // namespace

TEST_CASE("h7 rules: a register access needs the unit's clock")
{
    h7_model::Session session;
    const auto refused = [] { return take(rules::kClock); };
    spi2.CR2 = 5;
    CHECK(refused());
    CHECK(spi2.CR2.value == 0U); // ignored
    (void)static_cast<uint32_t>(chip.i2c[3].ISR);
    CHECK(refused());
    chip.tim[2].PSC = 5;
    CHECK(refused());
    CHECK(chip.tim[2].PSC.value == 0U);
    chip.usart[2].BRR = 130;
    CHECK(refused());
    rx.NDTR = 5;
    CHECK(refused());
    chip.gpio[1].BSRR = 1;
    CHECK(refused());
    CHECK(chip.gpio[1].ODR == 0U);
    chip.gpio[1].MODER = 0; // a plain register: seen at the next access
    h7_model::sync();
    CHECK(refused());
    chip.syscfg.CCCSR = 1;
    h7_model::sync();
    CHECK(refused());

    // Each clock on, at the unit's own bit.
    chip.rcc.APB1LENR = bit(14) | bit(1) | bit(18);
    chip.rcc.APB4ENR = bit(7) | bit(1);
    chip.rcc.AHB1ENR = bit(0);
    chip.rcc.AHB4ENR = bit(1);
    spi2.CR2 = 5;
    (void)static_cast<uint32_t>(chip.i2c[3].ISR);
    chip.tim[2].PSC = 5;
    chip.usart[2].BRR = 130;
    rx.NDTR = 5;
    chip.gpio[1].BSRR = 1;
    chip.gpio[1].MODER = 1;
    chip.syscfg.CCCSR = 0;
    CHECK(spi2.CR2.value == 5U);
    CHECK(chip.gpio[1].ODR == 1U);
}

TEST_CASE("h7 rules: a breach that nobody takes fails its case" * doctest::should_fail())
{
    h7_model::Session session;
    spi2.CR2 = 5;
}

// -- SPI and DMA -------------------------------------------------------------------

TEST_CASE("h7 rules: the SPI's configuration is write protected while it is on")
{
    const SpiOn on;
    spi2.CFG1 = 7;
    spi2.CFG2 = bit(22);
    spi2.CR2 = 4;
    spi2.CR1 = kSpe;
    spi2.CFG2 = bit(22) | bit(25);
    CHECK(take(rules::kSpiConfig));
    CHECK(spi2.CFG2.value == bit(22));
    spi2.CFG1 = 7U | bit(28);
    CHECK(take(rules::kSpiConfig));
    CHECK(spi2.CFG1.value == 7U);
    spi2.CR2 = 8;
    CHECK(take(rules::kSpiTsize));
    CHECK(spi2.CR2.value == 4U);

    spi2.CR1 = 0;
    spi2.CFG2 = bit(22) | bit(25);
    spi2.CR2 = 8;
    CHECK(spi2.CFG2.value == (bit(22) | bit(25)));
    CHECK(spi2.CR2.value == 8U);
}

TEST_CASE("h7 rules: the start order of an SPI with DMA")
{
    const SpiOn on;
    SUBCASE("in order")
    {
        spi2.CFG1 = kRxDma;
        rx.CR = kEn;
        tx.CR = kEn;
        spi2.CFG1 = kRxDma | kTxDma;
        spi2.CR1 = kSpe;
        CHECK_FALSE(take(rules::kSpiDmaStart));
    }
    SUBCASE("the RX stream before RXDMAEN")
    {
        rx.CR = kEn;
        CHECK(take(rules::kSpiDmaStart));
    }
    SUBCASE("the TX stream after TXDMAEN")
    {
        spi2.CFG1 = kRxDma | kTxDma;
        tx.CR = kEn;
        CHECK(take(rules::kSpiDmaStart));
    }
    SUBCASE("TXDMAEN after SPE")
    {
        spi2.CFG1 = kRxDma;
        rx.CR = kEn;
        tx.CR = kEn;
        spi2.CR1 = kSpe;
        spi2.CFG1 = kRxDma | kTxDma; // not write protected
        CHECK(take(rules::kSpiDmaStart));
        CHECK(spi2.CFG1.value == (kRxDma | kTxDma));
    }
}

TEST_CASE("h7 rules: the close order of an SPI with DMA")
{
    const SpiOn on;
    spi2.CFG1 = kRxDma;
    rx.CR = kEn;
    tx.CR = kEn;
    spi2.CFG1 = kRxDma | kTxDma;
    spi2.CR1 = kSpe;
    const auto stop = [](DMA_Stream_TypeDef &stream) {
        stream.CR = 0;
        while ((stream.CR & kEn) != 0U) {}
    };
    SUBCASE("in order")
    {
        stop(rx);
        stop(tx);
        spi2.CR1 = 0;
        spi2.CFG1 = 0;
        CHECK_FALSE(take(rules::kSpiDmaClose));
    }
    SUBCASE("SPE before the streams")
    {
        stop(rx);
        spi2.CR1 = 0;
        CHECK(take(rules::kSpiDmaClose));
    }
    SUBCASE("the requests before SPE")
    {
        stop(rx);
        stop(tx);
        spi2.CFG1 = 0;
        CHECK(take(rules::kSpiDmaClose));
    }
}

TEST_CASE("h7 rules: a DMA stream takes its setup only once EN reads 0")
{
    const SpiOn on;
    chip.dmamux[2].CCR = 0; // no SPI behind it
    rx.NDTR = 4;
    rx.CR = bit(10) | kEn;
    rx.NDTR = 8;
    CHECK(take(rules::kDmaConfig));
    rx.PAR = 1;
    CHECK(take(rules::kDmaConfig));
    rx.M0AR = 1;
    CHECK(take(rules::kDmaConfig));
    rx.FCR = 1;
    CHECK(take(rules::kDmaConfig));
    rx.CR = kEn; // MINC off
    CHECK(take(rules::kDmaConfig));
    CHECK(rx.CR.value == (bit(10) | kEn));
    CHECK(rx.NDTR.value == 4U);
    rx.CR = bit(10) | bit(2) | kEn; // an interrupt enable is free
    CHECK(rx.CR.value == (bit(10) | bit(2) | kEn));

    // Clearing EN isn't enough: it reads 1 until the current transfer has ended.
    rx.CR = bit(10);
    rx.NDTR = 8;
    CHECK(take(rules::kDmaConfig));
    CHECK((rx.CR & kEn) == kEn);
    CHECK((rx.CR & kEn) == 0U);
    rx.NDTR = 8;
    CHECK(rx.NDTR.value == 8U);
}

TEST_CASE("h7 rules: a DMA stream starts with its flags cleared")
{
    const SpiOn on;
    chip.dmamux[2].CCR = 0;
    chip.dma[0].LISR = bit(5 + 16); // TCIF2
    rx.CR = kEn;
    CHECK(take(rules::kDmaFlags));
    CHECK((rx.CR.value & kEn) == 0U);
    chip.dma[0].LIFCR = 0x3DU << 16U;
    chip.dma[0].LISR |= bit(5); // stream 0's own
    rx.CR = kEn;
    CHECK((rx.CR.value & kEn) != 0U);
}

// -- I2C -----------------------------------------------------------------------------

TEST_CASE("h7 rules: the I2C's software reset needs PE read back as 0")
{
    I2cOn on;
    constexpr uint32_t kBusy = bit(15);
    on.i2c.ISR.value |= kBusy;
    on.i2c.CR1 = 0;
    on.i2c.CR1 = 1;
    CHECK(take(rules::kI2cReset));
    CHECK((on.i2c.ISR.value & kBusy) != 0U); // no reset

    on.i2c.CR1 = 0;
    (void)static_cast<uint32_t>(on.i2c.CR1);
    on.i2c.CR1 = 1;
    CHECK((on.i2c.ISR.value & kBusy) == 0U);
}

TEST_CASE("h7 rules: the I2C's timing and filters change only with PE=0")
{
    I2cOn on;
    on.i2c.TIMINGR = 5;
    CHECK(take(rules::kI2cConfig));
    CHECK(on.i2c.TIMINGR.value == 0U);
    on.i2c.CR1 = 1U | (3U << 8U); // DNF
    CHECK(take(rules::kI2cConfig));
    CHECK(on.i2c.CR1.value == 1U);

    on.i2c.CR1 = 0;
    (void)static_cast<uint32_t>(on.i2c.CR1);
    on.i2c.TIMINGR = 5;
    on.i2c.CR1 = 1U | (3U << 8U);
    CHECK(on.i2c.TIMINGR.value == 5U);
}

TEST_CASE("h7 rules: the I2C's address and length hold while START is set, and TXDR waits for TXE")
{
    I2cOn on;
    const uint32_t start = bit(13) | (2U << 16U) | (0x28U << 1U);
    on.i2c.CR2 = start;
    on.i2c.CR2 = (3U << 16U) | (0x28U << 1U);
    CHECK(take(rules::kI2cStart));
    CHECK(on.i2c.CR2.value == start);
    on.i2c.CR2.value &= ~bit(13); // the address is out
    on.i2c.CR2 = (3U << 16U) | (0x28U << 1U);
    CHECK(on.i2c.CR2.value == ((3U << 16U) | (0x28U << 1U)));

    on.i2c.TXDR = 0x11;
    on.i2c.TXDR = 0x22;
    CHECK(take(rules::kI2cTxdr));
    CHECK(on.i2c.TXDR.value == 0x11U);
    on.i2c.ISR = 1; // flush
    on.i2c.TXDR = 0x22;
    CHECK(on.i2c.TXDR.value == 0x22U);
}

// -- TIM -----------------------------------------------------------------------------

TEST_CASE("h7 rules: a timer channel changes between input and output only while it is off")
{
    Tim3On on;
    on.tim.CCER = bit(4); // CC2E
    on.tim.CCMR1 = bit(8); // CC2S: input
    h7_model::sync();
    CHECK(take(rules::kTimSelect));
    CHECK(on.tim.CCMR1 == 0U);
    on.tim.CCMR1 = bit(0) | (6U << 12U); // CC1S of the channel that is off, and OC2M
    on.tim.CCER = 0;
    on.tim.CCMR1 |= bit(8);
    h7_model::sync();
    CHECK(on.tim.CCMR1 == (bit(0) | bit(8) | (6U << 12U)));
}

TEST_CASE("h7 rules: a timer loads its preloaded registers before it starts")
{
    Tim3On on;
    SUBCASE("the prescaler")
    {
        on.tim.PSC = 73;
        on.tim.CR1 = 1;
        CHECK(take(rules::kTimUpdate));
    }
    SUBCASE("the preloaded period")
    {
        on.tim.CR1 = bit(7); // ARPE
        on.tim.ARR = 9'599;
        on.tim.CR1 = bit(7) | 1U;
        CHECK(take(rules::kTimUpdate));
    }
    SUBCASE("with UG")
    {
        on.tim.CR1 = bit(7);
        on.tim.PSC = 73;
        on.tim.ARR = 9'599;
        on.tim.EGR = 1;
        on.tim.CR1 = bit(7) | 1U;
    }
    SUBCASE("a period without preload needs none")
    {
        on.tim.ARR = 9'599;
        on.tim.CR1 = 1;
    }
}

TEST_CASE("h7 rules: an encoder has no prescaler, and its range before it starts")
{
    Tim3On on;
    on.tim.PSC = 1;
    startEncoder(on.tim);
    CHECK(take(rules::kTimEncoder));
    on.tim.CR1 = 0;
    on.tim.PSC = 0;
    startEncoder(on.tim);
    CHECK_FALSE(take(rules::kTimEncoder));
    on.tim.ARR = 100;
    CHECK(take(rules::kTimEncoder));
}

TEST_CASE("h7 model: an encoder that starts before its pull-ups have risen counts them (HD-11)")
{
    Tim3On on;
    SUBCASE("too early")
    {
        connectEncoderPins();
        startEncoder(on.tim);
        CHECK(on.tim.CNT == 0U);
        h7_model::advance(h7_model::kPullUpRiseUs);
        CHECK(on.tim.CNT == 2U);
    }
    SUBCASE("settled")
    {
        connectEncoderPins();
        h7_model::advance(h7_model::kPullUpRiseUs);
        startEncoder(on.tim);
        h7_model::advance(100);
        CHECK(on.tim.CNT == 0U);
    }
    SUBCASE("settled, but not through the filter")
    {
        connectEncoderPins();
        on.tim.CCMR1 = 0xF1F1U; // the longest: fDTS/32, N=8
        h7_model::advance(h7_model::kPullUpRiseUs);
        on.tim.SMCR = 3;
        on.tim.CR1 = 1;
        CHECK(on.tim.CNT == 0U);
        h7_model::advance(2);
        CHECK(on.tim.CNT == 2U);
    }
}

TEST_CASE("h7 model: a running counter moves with each read, by its prescaler, and wraps at its period")
{
    Tim3On on;
    on.tim.ARR = 9;
    on.tim.PSC = 1;
    on.tim.EGR = 1;
    CHECK(on.tim.CNT == 0U); // stopped
    on.tim.CR1 = 1;
    CHECK(on.tim.CNT == 4U);
    CHECK(on.tim.CNT == 8U);
    CHECK(on.tim.CNT == 2U);
}

// -- USART ---------------------------------------------------------------------------

TEST_CASE("h7 rules: the USART's frame, rate and FIFO mode change only while it is off")
{
    h7_model::Session session;
    chip.rcc.APB1LENR = bit(18);
    USART_TypeDef &usart = chip.usart[2];
    usart.BRR = 130;
    usart.CR1 = bit(29) | bit(3) | bit(2) | bit(0); // FIFOEN, TE, RE, UE in one write
    usart.BRR = 40;
    CHECK(take(rules::kUsartConfig));
    CHECK(usart.BRR.value == 130U);
    usart.CR1 = bit(3) | bit(2) | bit(0);
    CHECK(take(rules::kUsartConfig));
    CHECK((usart.CR1.value & bit(29)) != 0U);
    usart.CR2 = bit(13); // STOP
    CHECK(take(rules::kUsartConfig));
    usart.CR3 = bit(3); // HDSEL
    CHECK(take(rules::kUsartConfig));
    usart.PRESC = 1;
    CHECK(take(rules::kUsartConfig));

    usart.CR3 = bit(23); // TXFTIE is free
    usart.CR1 = 0;
    usart.BRR = 40;
    usart.CR2 = bit(13);
    CHECK(usart.BRR.value == 40U);
}
