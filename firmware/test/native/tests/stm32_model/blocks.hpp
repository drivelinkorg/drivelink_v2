#pragma once
// The register blocks that the H723 and the F411 share: the DMA controller with
// its streams, and the timers. The layout is the F411's (stm32_f4_model checks it
// against ST's header). Each chip's model.cpp defines the hooks.
#include <cstdint>

#include "hooked_reg.hpp"

namespace stm32_model {
enum class StreamReg : uint8_t { Cr, Ndtr, Par, M0ar, Fcr };
enum class DmaReg : uint8_t { Lifcr, Hifcr };
enum class TimReg : uint8_t { Cr1, Cr2, Smcr, Sr, Egr, Ccer, Cnt, Psc, Arr, Bdtr };

void onRead(const void *reg, StreamReg which);
void onRead(const void *reg, DmaReg which);
void onRead(const void *reg, TimReg which);
void onWrite(void *reg, StreamReg which, uint32_t value);
void onWrite(void *reg, DmaReg which, uint32_t value);
void onWrite(void *reg, TimReg which, uint32_t value);
} // namespace stm32_model

struct DMA_Stream_TypeDef {
    HookedReg<stm32_model::StreamReg::Cr> CR;
    HookedReg<stm32_model::StreamReg::Ndtr> NDTR;
    HookedReg<stm32_model::StreamReg::Par> PAR;
    HookedReg<stm32_model::StreamReg::M0ar> M0AR;
    uint32_t M1AR = 0;
    HookedReg<stm32_model::StreamReg::Fcr> FCR;
};

struct DMA_TypeDef {
    uint32_t LISR = 0;
    uint32_t HISR = 0;
    HookedReg<stm32_model::DmaReg::Lifcr> LIFCR;
    HookedReg<stm32_model::DmaReg::Hifcr> HIFCR;
};

struct TIM_TypeDef {
    HookedReg<stm32_model::TimReg::Cr1> CR1;
    HookedReg<stm32_model::TimReg::Cr2> CR2;
    HookedReg<stm32_model::TimReg::Smcr> SMCR;
    uint32_t DIER = 0;
    HookedReg<stm32_model::TimReg::Sr> SR;
    HookedReg<stm32_model::TimReg::Egr> EGR;
    uint32_t CCMR1 = 0;
    uint32_t CCMR2 = 0;
    HookedReg<stm32_model::TimReg::Ccer> CCER;
    HookedReg<stm32_model::TimReg::Cnt> CNT;
    HookedReg<stm32_model::TimReg::Psc> PSC;
    HookedReg<stm32_model::TimReg::Arr> ARR;
    uint32_t RCR = 0;
    uint32_t CCR1 = 0;
    uint32_t CCR2 = 0;
    uint32_t CCR3 = 0;
    uint32_t CCR4 = 0;
    HookedReg<stm32_model::TimReg::Bdtr> BDTR;
    uint32_t DCR = 0;
    uint32_t DMAR = 0;
    uint32_t OR = 0;
};
