#pragma once
#include <cstdint>

struct TimerStatus {
    uint32_t bits = 0;
    void operator=(uint32_t value) { bits &= value; }
};
struct TimerRegisters {
    uint32_t DIER = 0;
    uint32_t CCR1 = 0;
    TimerStatus SR;
};
extern TimerRegisters* const TIM5;
inline constexpr uint32_t TIM_SR_UIF = 1;
inline constexpr uint32_t TIM_SR_CC1IF = 2;
inline constexpr uint32_t TIM_DIER_CC1IE = 2;
inline constexpr int TIM5_IRQn = 50;
void NVIC_SetPendingIRQ(int);
