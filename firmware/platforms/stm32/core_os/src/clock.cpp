#include "stm32_core_os/clock.hpp"

#include "core_os/clock.hpp"
#include "stm32_boot/timer_sample.hpp"
#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"

namespace {
volatile uint32_t wraps = 0u;
volatile uint32_t max_isr_latency_us = 0u;
volatile uint32_t missed_overflows = 0u;
uint32_t expected_wrap_cycles = 0u;
uint32_t last_wrap_cyccnt = 0u;
bool has_wrap_sample = false;
}

bool stm32_core_os::startClock(uint32_t timer_hz, uint32_t cpu_hz)
{
    if (timer_hz == 0 || timer_hz % 1'000'000 != 0 || timer_hz / 1'000'000 > 65536) {
        return false;
    }

    wraps = 0u;
    max_isr_latency_us = 0u;
    missed_overflows = 0u;
    expected_wrap_cycles = (cpu_hz / 1'000'000u) * 65536u;
    last_wrap_cyccnt = 0u;
    has_wrap_sample = false;

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    __DSB();
    DWT->LAR = 0xC5ACCE55u;
    __DSB();
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM6);
    (void)RCC->APB1LENR;
    TIM6->CR1 = TIM_CR1_URS;
    TIM6->PSC = timer_hz / 1'000'000 - 1;
    TIM6->ARR = UINT16_MAX;
    TIM6->EGR = TIM_EGR_UG;
    TIM6->SR = 0;
    TIM6->DIER = TIM_DIER_UIE;
    NVIC_ClearPendingIRQ(TIM6_DAC_IRQn);
    NVIC_SetPriority(TIM6_DAC_IRQn, 4); // No FreeRTOS calls.
    NVIC_EnableIRQ(TIM6_DAC_IRQn);
    TIM6->CR1 = TIM_CR1_URS | TIM_CR1_CEN;
    return true;
}

stm32_core_os::ClockDiagnostics stm32_core_os::clockDiagnostics()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    const ClockDiagnostics snapshot{
        wraps,
        max_isr_latency_us,
        missed_overflows,
    };
    __set_PRIMASK(mask);
    return snapshot;
}

extern "C" void TIM6_DAC_IRQHandler()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    if ((TIM6->SR & TIM_SR_UIF) != 0) {
        const uint32_t latency_us = static_cast<uint16_t>(TIM6->CNT);
        const uint32_t now_cyccnt = DWT->CYCCNT;
        TIM6->SR = 0;
        (void)TIM6->SR;
        wraps = wraps + 1u;
        if (latency_us > max_isr_latency_us) {
            max_isr_latency_us = latency_us;
        }
        if (has_wrap_sample && expected_wrap_cycles != 0u) {
            const uint32_t delta = now_cyccnt - last_wrap_cyccnt;
            if (stm32_boot::overflowDeltaMissedWrap(delta, expected_wrap_cycles)) {
                missed_overflows = missed_overflows + 1u;
            }
        }
        last_wrap_cyccnt = now_cyccnt;
        has_wrap_sample = true;
    }
    __set_PRIMASK(mask);
}

int64_t core_os::nowUs()
{
    // Snapshot the overflow count and counter without racing the timer IRQ.
    // If hardware overflowed before the flag read, read the low word again.
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    const auto high = wraps;
    auto count = static_cast<uint16_t>(TIM6->CNT);
    const bool pending = (TIM6->SR & TIM_SR_UIF) != 0;
    if (pending) {
        count = static_cast<uint16_t>(TIM6->CNT);
    }
    __set_PRIMASK(mask);
    return stm32_boot::extendedTimerUs(high, count, pending);
}
