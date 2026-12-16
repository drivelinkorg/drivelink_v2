// The SPI master's platform hooks on the H723: the TIM5 microsecond clock,
// a DWT cycle-count spin for one SCK period, the .dma_bss bounds (D-46) and
// a FreeRTOS sleep for drain().
#include "core_os/clock.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "stm32_spi/master.hpp"
#include "stm32h7xx.h"
#include "tick_util.hpp"

extern "C" {
extern uint8_t _s_dma_bss[];
extern uint8_t _e_dma_bss[];
}

namespace stm32_spi::os {

int64_t nowUs() noexcept { return core_os::nowUs(); }

void waitSckPeriod(uint32_t sck_hz) noexcept
{
    // DWT CYCCNT runs from startClock() (stm32_core_os clock.cpp).
    if (sck_hz == 0U) { return; }
    const uint32_t cycles = SystemCoreClock / sck_hz + 1U;
    const uint32_t start = DWT->CYCCNT;
    while (DWT->CYCCNT - start < cycles) {}
}

bool inDmaRegion(const void *p, size_t len) noexcept
{
    const auto begin = reinterpret_cast<uintptr_t>(p);
    const auto lo = reinterpret_cast<uintptr_t>(_s_dma_bss);
    const auto hi = reinterpret_cast<uintptr_t>(_e_dma_bss);
    return begin >= lo && begin <= hi && len <= hi - begin;
}

void sleepMs(uint32_t ms) noexcept { vTaskDelay(rtos_util::msToTicksCeil(ms)); }

} // namespace stm32_spi::os
