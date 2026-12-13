#include "stm32_core_os/clock.hpp"

#include "core_os/clock.hpp"
#include "stm32_boot/timer_sample.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"

namespace {

volatile uint32_t wraps = 0u;
volatile uint32_t max_isr_latency_us = 0u;
constexpr uint32_t kTimerIrqPriority = 5u;
static_assert(kTimerIrqPriority >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY &&
              kTimerIrqPriority < (1u << __NVIC_PRIO_BITS));

}  // namespace

bool stm32_core_os::startClock(uint32_t timer_hz)
{
    if (timer_hz == 0 || timer_hz % 1'000'000 != 0 || timer_hz / 1'000'000 > 65536) {
        return false;
    }
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    __DSB();
    DWT->LAR = 0xC5ACCE55u;
    __DSB();
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM5);
    (void)RCC->APB1LENR;
    TIM5->CR1 = TIM_CR1_URS;
    TIM5->PSC = timer_hz / 1'000'000 - 1;
    TIM5->ARR = UINT32_MAX;
    TIM5->EGR = TIM_EGR_UG;
    TIM5->SR = 0;
    TIM5->DIER = TIM_DIER_UIE;
    NVIC_ClearPendingIRQ(TIM5_IRQn);
    NVIC_SetPriority(TIM5_IRQn, kTimerIrqPriority);
    NVIC_EnableIRQ(TIM5_IRQn);
    TIM5->CR1 = TIM_CR1_URS | TIM_CR1_CEN;
    return true;
}

stm32_core_os::ClockDiagnostics stm32_core_os::clockDiagnostics()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    const ClockDiagnostics snapshot{wraps, max_isr_latency_us, alarmLatencyUs()};
    __set_PRIMASK(mask);
    return snapshot;
}

extern "C" void TIM5_IRQHandler()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    if ((TIM5->SR & TIM_SR_UIF) != 0) {
        const uint32_t latency = TIM5->CNT;
        TIM5->SR = ~TIM_SR_UIF;
        (void)TIM5->SR;
        wraps = wraps + 1u;
        if (latency > max_isr_latency_us) {
            max_isr_latency_us = latency;
        }
    }
    __set_PRIMASK(mask);
    BaseType_t woken = pdFALSE;
    stm32_core_os::timerInterrupt(static_cast<uint64_t>(core_os::nowUs()), woken);
    portYIELD_FROM_ISR(woken);
}

// FreeRTOS run-time stats (CPU load): TIM5's raw 32-bit microseconds. Called
// from every context switch, so it reads the count alone.
extern "C" uint32_t drivelinkRunTimeCounter(void) { return TIM5->CNT; }

int64_t core_os::nowUs()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    const auto high = wraps;
    auto count = TIM5->CNT;
    const bool pending = (TIM5->SR & TIM_SR_UIF) != 0;
    if (pending) {
        count = TIM5->CNT;
    }
    __set_PRIMASK(mask);
    return static_cast<int64_t>(stm32_boot::extendedTimerUs32(high, count, pending));
}
