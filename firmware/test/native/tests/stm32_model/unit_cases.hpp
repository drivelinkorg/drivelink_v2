#pragma once
// The cases that break and keep the rules of the DMA streams and the timers,
// for the rule tests of both chips. The caller has turned the clocks on.
#include "units.hpp"

namespace stm32_model {

using hw_rules::take;

/// `look` makes the model look at its plain registers.
struct TimCase {
    TIM_TypeDef &tim;
    const TimRules &rules;
    void (*look)();
};

inline void casesOfStreamSetup(DMA_Stream_TypeDef &stream, const DmaRules &rules)
{
    stream.NDTR = 4;
    stream.CR = bit(10) | kDmaEn; // MINC
    stream.NDTR = 8;
    CHECK(take(rules.config));
    stream.PAR = 1;
    CHECK(take(rules.config));
    stream.M0AR = 1;
    CHECK(take(rules.config));
    stream.FCR = 1;
    CHECK(take(rules.config));
    stream.CR = kDmaEn; // MINC off
    CHECK(take(rules.config));
    CHECK(stream.CR.value == (bit(10) | kDmaEn));
    CHECK(stream.NDTR.value == 4U);
    stream.CR = bit(10) | bit(2) | kDmaEn; // an interrupt enable is free
    CHECK(stream.CR.value == (bit(10) | bit(2) | kDmaEn));

    // Clearing EN isn't enough: it reads 1 until the current transfer has ended.
    stream.CR = bit(10);
    stream.NDTR = 8;
    CHECK(take(rules.config));
    CHECK((stream.CR & kDmaEn) == kDmaEn);
    CHECK((stream.CR & kDmaEn) == 0U);
    stream.NDTR = 8;
    CHECK(stream.NDTR.value == 8U);
}

/// Stream 2, whose flags sit at bits 16 to 21 of LISR.
inline void casesOfStreamFlags(DMA_TypeDef &dma, DMA_Stream_TypeDef &stream2, const DmaRules &rules)
{
    dma.LISR = bit(5 + 16); // TCIF2
    stream2.CR = kDmaEn;
    CHECK(take(rules.flags));
    CHECK((stream2.CR.value & kDmaEn) == 0U);
    dma.LIFCR = 0x3DU << 16U;
    dma.LISR |= bit(5); // stream 0's own
    stream2.CR = kDmaEn;
    CHECK((stream2.CR.value & kDmaEn) != 0U);
}

inline void casesOfCaptureSelect(const TimCase &c)
{
    c.tim.CCER = bit(4);  // CC2E
    c.tim.CCMR1 = bit(8); // CC2S: input
    c.look();
    CHECK(take(c.rules.select));
    CHECK(c.tim.CCMR1 == 0U);
    c.tim.CCMR1 = bit(0) | (6U << 12U); // CC1S of the channel that is off, and OC2M
    c.tim.CCER = 0;
    c.tim.CCMR1 |= bit(8);
    c.look();
    CHECK(c.tim.CCMR1 == (bit(0) | bit(8) | (6U << 12U)));
}

inline void casesOfUpdate(const TimCase &c)
{
    constexpr uint32_t kArpe = bit(7);
    SUBCASE("the prescaler")
    {
        c.tim.PSC = 73;
        c.tim.CR1 = 1;
        CHECK(take(c.rules.update));
    }
    SUBCASE("the preloaded period")
    {
        c.tim.CR1 = kArpe;
        c.tim.ARR = 9'599;
        c.tim.CR1 = kArpe | 1U;
        CHECK(take(c.rules.update));
    }
    SUBCASE("with UG")
    {
        c.tim.CR1 = kArpe;
        c.tim.PSC = 73;
        c.tim.ARR = 9'599;
        c.tim.EGR = 1;
        c.tim.CR1 = kArpe | 1U;
        CHECK_FALSE(take(c.rules.update));
    }
    SUBCASE("a period without preload needs none")
    {
        c.tim.ARR = 9'599;
        c.tim.CR1 = 1;
        CHECK_FALSE(take(c.rules.update));
    }
}

/// Encoder mode 3 on both inputs, unfiltered, counting from 0.
inline void startEncoder(TIM_TypeDef &tim)
{
    tim.CCMR1 = bit(0) | bit(8);
    tim.SMCR = 3;
    tim.EGR = 1;
    tim.CNT = 0;
    tim.CR1 = 1;
}

/// `unprescaled`: the manual asks for PSC=0 in this timer's encoder mode.
inline void casesOfEncoderSetup(const TimCase &c, bool unprescaled)
{
    c.tim.PSC = 1;
    startEncoder(c.tim);
    CHECK(take(c.rules.encoder) == unprescaled);
    c.tim.CR1 = 0;
    c.tim.PSC = 0;
    startEncoder(c.tim);
    CHECK_FALSE(take(c.rules.encoder));
    c.tim.ARR = 100;
    CHECK(take(c.rules.encoder));
}

} // namespace stm32_model
