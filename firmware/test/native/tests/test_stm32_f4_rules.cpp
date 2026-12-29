// The F411 register model's own cases: each hardware rule broken and kept on the
// bare registers (tests/stm32_f4_model/rules.hpp). The I2C slave's rules have
// theirs in test_stm32_f4_i2c_slave.cpp, beside the model of that unit.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstdint>

#include "rules.hpp"
#include "stm32_device.h"
#include "stm32_model/unit_cases.hpp"

namespace f4_shim {
RCC_TypeDef rcc;
} // namespace f4_shim

namespace {

using f4_model::chip;
using namespace stm32_model;
namespace rules = f4_model::rules;

constexpr DmaRules kDmaRules{rules::kDmaConfig, rules::kDmaFlags};
constexpr TimRules kTimRules{rules::kTimSelect, rules::kTimUpdate, rules::kTimEncoder};

SPI_TypeDef &spi2 = chip.spi[1];
DMA_Stream_TypeDef &stream2 = chip.dma[0].streams[2];

/// SPI2, DMA1 and TIM3 with their clocks on.
struct Clocked {
    f4_model::Session session;
    TimCase tim3{chip.tim[2], kTimRules, &f4_model::sync};
    Clocked()
    {
        f4_shim::rcc.APB1ENR = RCC_APB1ENR_SPI2EN | RCC_APB1ENR_TIM3EN;
        f4_shim::rcc.APB2ENR = 0;
        f4_shim::rcc.AHB1ENR = RCC_AHB1ENR_DMA1EN;
    }
};

} // namespace

TEST_CASE("f4 rules: a register access needs the unit's clock")
{
    const Clocked on;
    spi2.CR2 = 1;
    stream2.NDTR = 5;
    chip.tim[2].PSC = 5;
    CHECK_FALSE(take(rules::kClock));
    chip.spi[0].CR2 = 1; // SPI1, on APB2
    CHECK(take(rules::kClock));
    chip.dma[1].streams[2].NDTR = 5;
    CHECK(take(rules::kClock));
    chip.tim[8].PSC = 5; // TIM9, on APB2
    CHECK(take(rules::kClock));
    CHECK(chip.tim[8].PSC.value == 0U);
    f4_shim::rcc.APB2ENR = RCC_APB2ENR_SPI1EN | RCC_APB2ENR_TIM9EN;
    f4_shim::rcc.AHB1ENR = RCC_AHB1ENR_DMA2EN;
    chip.spi[0].CR2 = 1;
    chip.dma[1].streams[2].NDTR = 5;
    chip.tim[8].PSC = 5;
    CHECK(chip.tim[8].PSC.value == 5U);
}

TEST_CASE("f4 rules: the SPI's clock mode and frame change only while it is off")
{
    const Clocked on;
    constexpr uint32_t kOn = SPI_CR1_CPOL | SPI_CR1_SPE;
    constexpr std::array<uint32_t, 3> kConfig{SPI_CR1_CPHA, SPI_CR1_DFF, SPI_CR1_CRCEN};
    spi2.CR1 = SPI_CR1_CPOL;
    spi2.CR1 = kOn;
    CHECK_FALSE(take(rules::kSpiConfig));
    for (const uint32_t config : kConfig) {
        spi2.CR1 = kOn | config;
        CHECK(take(rules::kSpiConfig));
        spi2.CR1 = kOn;
        CHECK(take(rules::kSpiConfig));
    }
    spi2.CR1 = 0;
    CHECK_FALSE(take(rules::kSpiConfig));
}

TEST_CASE("f4 rules: a DMA stream is off before its SPI")
{
    const Clocked on;
    stream2.PAR = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&spi2.DR));
    stream2.CR = kDmaEn;
    spi2.CR1 = SPI_CR1_SPE;
    SUBCASE("SPE first")
    {
        spi2.CR1 = 0;
        CHECK(take(rules::kSpiDmaClose));
    }
    SUBCASE("EN not read back as 0")
    {
        stream2.CR = 0;
        spi2.CR1 = 0;
        CHECK(take(rules::kSpiDmaClose));
    }
    SUBCASE("in order")
    {
        stream2.CR = 0;
        while ((stream2.CR & kDmaEn) != 0U) {}
        spi2.CR1 = 0;
        CHECK_FALSE(take(rules::kSpiDmaClose));
    }
}

TEST_CASE("f4 rules: a DMA stream takes its setup only once EN reads 0")
{
    const Clocked on;
    casesOfStreamSetup(stream2, kDmaRules);
}

TEST_CASE("f4 rules: a DMA stream starts with its flags cleared")
{
    const Clocked on;
    casesOfStreamFlags(chip.dma[0].regs, stream2, kDmaRules);
}

TEST_CASE("f4 rules: a timer channel changes between input and output only while it is off")
{
    const Clocked on;
    casesOfCaptureSelect(on.tim3);
}

TEST_CASE("f4 rules: a timer loads its preloaded registers before it starts")
{
    const Clocked on;
    casesOfUpdate(on.tim3);
}

TEST_CASE("f4 rules: an encoder has no prescaler, and its range before it starts")
{
    const Clocked on;
    casesOfEncoderSetup(on.tim3);
}
