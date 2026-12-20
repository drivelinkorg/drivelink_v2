#include "clocks.hpp"

#include "aux_f411/clock_plan.hpp"
#include "stm32_device.h"
#include "stm32f4xx_ll_rcc.h"

namespace {

using aux_f411::kClockPlan;
using aux_f411::kClocks;

constexpr uint32_t kReadyPolls = 1'000'000u; // far above any start-up time at 16 MHz

template <typename Done>
bool waitFor(Done done) noexcept
{
    for (uint32_t i = 0; i < kReadyPolls; ++i) {
        if (done()) {
            return true;
        }
    }
    return false;
}

constexpr uint32_t log2Of(uint32_t value)
{
    uint32_t bits = 0u;
    while ((1u << bits) < value) {
        ++bits;
    }
    return bits;
}

/// RCC_CFGR HPRE (RM0383): 0xxx /1, then 1000 /2 up to 1011 /16 and
/// 1100 /64 up to 1111 /512 (there is no /32).
constexpr uint32_t hpreBits(uint16_t div)
{
    if (div == 1u) {
        return 0u;
    }
    const uint32_t bits = log2Of(div);
    return (0x8u | (bits <= 4u ? bits - 1u : bits - 2u)) << RCC_CFGR_HPRE_Pos;
}

/// RCC_CFGR PPRE1 and PPRE2 (RM0383): 0xx /1, then 100 /2 up to 111 /16.
constexpr uint32_t ppreBits(uint8_t div, uint32_t shift)
{
    return div == 1u ? 0u : (0x4u | (log2Of(div) - 1u)) << shift;
}

static_assert(hpreBits(1u) == RCC_CFGR_HPRE_DIV1 && hpreBits(16u) == RCC_CFGR_HPRE_DIV16 &&
              hpreBits(64u) == RCC_CFGR_HPRE_DIV64 && hpreBits(512u) == RCC_CFGR_HPRE_DIV512);
static_assert(ppreBits(2u, RCC_CFGR_PPRE1_Pos) == RCC_CFGR_PPRE1_DIV2 &&
              ppreBits(16u, RCC_CFGR_PPRE2_Pos) == RCC_CFGR_PPRE2_DIV16);

constexpr uint32_t kCfgrDividers = hpreBits(kClockPlan.hpre) |
                                   ppreBits(kClockPlan.ppre1, RCC_CFGR_PPRE1_Pos) |
                                   ppreBits(kClockPlan.ppre2, RCC_CFGR_PPRE2_Pos);
constexpr uint32_t kCfgrDividerMask = RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2;

constexpr uint32_t kPllcfgr = RCC_PLLCFGR_PLLSRC_HSE |
                              (uint32_t{kClockPlan.pll.m} << RCC_PLLCFGR_PLLM_Pos) |
                              (uint32_t{kClockPlan.pll.n} << RCC_PLLCFGR_PLLN_Pos) |
                              (uint32_t{kClockPlan.pll.p / 2u - 1u} << RCC_PLLCFGR_PLLP_Pos) |
                              (uint32_t{kClockPlan.pll.q} << RCC_PLLCFGR_PLLQ_Pos);
constexpr uint32_t kPllcfgrMask = RCC_PLLCFGR_PLLSRC | RCC_PLLCFGR_PLLM | RCC_PLLCFGR_PLLN |
                                  RCC_PLLCFGR_PLLP | RCC_PLLCFGR_PLLQ;

constexpr uint32_t kVosBits = uint32_t{static_cast<uint8_t>(kClockPlan.vos)} << PWR_CR_VOS_Pos;
constexpr uint32_t kLatency = uint32_t{kClocks.flash_wait_states} << FLASH_ACR_LATENCY_Pos;

/// Run from the HSI with the PLL off, whatever ran before (reset, or ROM
/// DFU's PLL from the HSE). The HSE and its clock security system go off too.
bool fallBackToHsi() noexcept
{
    RCC->CR |= RCC_CR_HSION;
    if (!waitFor([] { return (RCC->CR & RCC_CR_HSIRDY) != 0u; })) {
        return false;
    }
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
    if (!waitFor([] { return (RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_HSI; })) {
        return false;
    }
    RCC->CR &= ~(RCC_CR_PLLON | RCC_CR_CSSON);
    if (!waitFor([] { return (RCC->CR & RCC_CR_PLLRDY) == 0u; })) {
        return false;
    }
    RCC->CR &= ~RCC_CR_HSEON;
    if (!waitFor([] { return (RCC->CR & RCC_CR_HSERDY) == 0u; })) {
        return false;
    }
    RCC->CR &= ~RCC_CR_HSEBYP; // writable only with the HSE off (RM0383 RCC_CR)
    return true;
}

} // namespace

bool aux_f411::initClocks() noexcept
{
    if (!fallBackToHsi()) {
        return false;
    }
    // VOS is written with the PLL off and takes effect once it runs (RM0383 PWR_CR).
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR);
    PWR->CR = (PWR->CR & ~PWR_CR_VOS) | kVosBits;

    RCC->CR |= RCC_CR_HSEON; // a crystal on the Black Pill, not a bypass clock
    if (!waitFor([] { return (RCC->CR & RCC_CR_HSERDY) != 0u; })) {
        (void)fallBackToHsi();
        return false;
    }
    RCC->PLLCFGR = (RCC->PLLCFGR & ~kPllcfgrMask) | kPllcfgr;
    RCC->CR |= RCC_CR_PLLON;
    if (!waitFor([] { return (RCC->CR & RCC_CR_PLLRDY) != 0u; }) ||
        !waitFor([] { return (PWR->CSR & PWR_CSR_VOSRDY) != 0u; })) {
        (void)fallBackToHsi();
        return false;
    }

    // Wait states before the faster clock, read back (RM0383 "Increasing the
    // CPU frequency"); prefetch and both caches on.
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | kLatency | FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    if ((FLASH->ACR & FLASH_ACR_LATENCY) != kLatency) {
        (void)fallBackToHsi();
        return false;
    }
    RCC->CFGR = (RCC->CFGR & ~kCfgrDividerMask) | kCfgrDividers;
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    if (!waitFor([] { return (RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL; })) {
        (void)fallBackToHsi();
        return false;
    }

    SystemCoreClockUpdate();
    const auto rates = queryClockRates();
    if (SystemCoreClock != kClocks.hclk_hz || rates.sysclk_hz != kClocks.sysclk_hz ||
        rates.hclk_hz != kClocks.hclk_hz || rates.pclk1_hz != kClocks.pclk1_hz ||
        rates.pclk2_hz != kClocks.pclk2_hz) {
        (void)fallBackToHsi(); // every failure leaves the core on the HSI
        return false;
    }
    return true;
}

aux_f411::ClockRates aux_f411::queryClockRates() noexcept
{
    LL_RCC_ClocksTypeDef clocks{};
    LL_RCC_GetSystemClocksFreq(&clocks);
    return {clocks.SYSCLK_Frequency, clocks.HCLK_Frequency, clocks.PCLK1_Frequency, clocks.PCLK2_Frequency};
}
