// The STM32F411 timers with output or encoder channels (RM0383's TIM1,
// TIM2..TIM5 and TIM9..TIM11 chapters; ST CMSIS stm32f411xe.h): TIM1
// (advanced, APB2), TIM2..TIM5 (TIM2 and TIM5 32-bit, APB1) and TIM9..TIM11
// (APB2). TIM9 has two channels and TIM10/11
// one; none of TIM9..TIM11 has the encoder interface or a BDTR. TIM1 CH4 is
// on PA11, the USB D- pin on the WeAct Black Pill.
#include "stm32_tim/timer.hpp"

#include <array>
#include <cstddef>

#include "stm32_device.h"
#include "stm32_tim/tim_regs.hpp"
#include "tim_regs_cmsis_checks.hpp"

namespace stm32_tim {
namespace {

// The driver's own bit names against CMSIS (the rest in tim_regs_cmsis_checks.hpp).
// The F4's OCxM is three bits: the driver's OCxM[3] (CCMR bit 16 or 24) is
// reserved there and always written 0, since the two modes it uses have bit 3
// clear.
static_assert(regs::kOcPwm1 < 8U && regs::kOcForceInactive < 8U);
static_assert(regs::ocModeMask(1) == (TIM_CCMR1_OC1M | (1U << 16)));
static_assert(regs::ocModeMask(2) == (TIM_CCMR1_OC2M | (1U << 24)));

// RCC_APB1ENR/APB1RSTR and RCC_APB2ENR/APB2RSTR: a timer's reset bit sits at
// its enable bit.
constexpr uintptr_t kApb1Enable = RCC_BASE + offsetof(RCC_TypeDef, APB1ENR);
constexpr uintptr_t kApb1Reset = RCC_BASE + offsetof(RCC_TypeDef, APB1RSTR);
constexpr uintptr_t kApb2Enable = RCC_BASE + offsetof(RCC_TypeDef, APB2ENR);
constexpr uintptr_t kApb2Reset = RCC_BASE + offsetof(RCC_TypeDef, APB2RSTR);
static_assert(RCC_APB1RSTR_TIM2RST_Pos == RCC_APB1ENR_TIM2EN_Pos &&
              RCC_APB1RSTR_TIM3RST_Pos == RCC_APB1ENR_TIM3EN_Pos &&
              RCC_APB1RSTR_TIM4RST_Pos == RCC_APB1ENR_TIM4EN_Pos &&
              RCC_APB1RSTR_TIM5RST_Pos == RCC_APB1ENR_TIM5EN_Pos);
static_assert(RCC_APB2RSTR_TIM1RST_Pos == RCC_APB2ENR_TIM1EN_Pos &&
              RCC_APB2RSTR_TIM9RST_Pos == RCC_APB2ENR_TIM9EN_Pos &&
              RCC_APB2RSTR_TIM10RST_Pos == RCC_APB2ENR_TIM10EN_Pos &&
              RCC_APB2RSTR_TIM11RST_Pos == RCC_APB2ENR_TIM11EN_Pos);

constexpr std::array<UnitInfo, 8> kUnits{{
    {.unit = 1, .base = TIM1_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM1EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 4,
     .counter32 = false, .main_output = true, .encoder = true},
    {.unit = 2, .base = TIM2_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1ENR_TIM2EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 3, .base = TIM3_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1ENR_TIM3EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 4, .base = TIM4_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1ENR_TIM4EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 5, .base = TIM5_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1ENR_TIM5EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 9, .base = TIM9_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM9EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 2,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 10, .base = TIM10_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM10EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 11, .base = TIM11_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM11EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
}};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_tim
