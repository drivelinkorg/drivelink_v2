// The STM32H72x/73x timers with output or encoder channels (RM0468; ST CMSIS
// stm32h723xx.h IS_TIM_* instance lists). TIM6/7 have no channels. TIM23 and
// TIM24 (APB1H) have no pins on the WeAct's VGT6 package, so they are left
// out until a board with a larger package needs them.
#include "stm32_tim/timer.hpp"

#include <array>
#include <cstddef>

#include "stm32_device.h"
#include "stm32_tim/tim_regs.hpp"
#include "tim_regs_cmsis_checks.hpp"

namespace stm32_tim {
namespace {

// The driver's own bit names against CMSIS (the rest in tim_regs_cmsis_checks.hpp).
static_assert(regs::ocModeMask(1) == TIM_CCMR1_OC1M);
static_assert(regs::ocModeMask(2) == TIM_CCMR1_OC2M);

// RCC_APB1LENR/APB1LRSTR and RCC_APB2ENR/APB2RSTR: a timer's reset bit sits at
// its enable bit.
constexpr uintptr_t kApb1Enable = RCC_BASE + offsetof(RCC_TypeDef, APB1LENR);
constexpr uintptr_t kApb1Reset = RCC_BASE + offsetof(RCC_TypeDef, APB1LRSTR);
constexpr uintptr_t kApb2Enable = RCC_BASE + offsetof(RCC_TypeDef, APB2ENR);
constexpr uintptr_t kApb2Reset = RCC_BASE + offsetof(RCC_TypeDef, APB2RSTR);
static_assert(RCC_APB1LRSTR_TIM2RST_Pos == RCC_APB1LENR_TIM2EN_Pos &&
              RCC_APB1LRSTR_TIM3RST_Pos == RCC_APB1LENR_TIM3EN_Pos &&
              RCC_APB1LRSTR_TIM4RST_Pos == RCC_APB1LENR_TIM4EN_Pos &&
              RCC_APB1LRSTR_TIM5RST_Pos == RCC_APB1LENR_TIM5EN_Pos &&
              RCC_APB1LRSTR_TIM12RST_Pos == RCC_APB1LENR_TIM12EN_Pos &&
              RCC_APB1LRSTR_TIM13RST_Pos == RCC_APB1LENR_TIM13EN_Pos &&
              RCC_APB1LRSTR_TIM14RST_Pos == RCC_APB1LENR_TIM14EN_Pos);
static_assert(RCC_APB2RSTR_TIM1RST_Pos == RCC_APB2ENR_TIM1EN_Pos &&
              RCC_APB2RSTR_TIM8RST_Pos == RCC_APB2ENR_TIM8EN_Pos &&
              RCC_APB2RSTR_TIM15RST_Pos == RCC_APB2ENR_TIM15EN_Pos &&
              RCC_APB2RSTR_TIM16RST_Pos == RCC_APB2ENR_TIM16EN_Pos &&
              RCC_APB2RSTR_TIM17RST_Pos == RCC_APB2ENR_TIM17EN_Pos);

constexpr std::array<UnitInfo, 12> kUnits{{
    {.unit = 1, .base = TIM1_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM1EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 4,
     .counter32 = false, .main_output = true, .encoder = true},
    {.unit = 2, .base = TIM2_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM2EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 3, .base = TIM3_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM3EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 4, .base = TIM4_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM4EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 5, .base = TIM5_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM5EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 8, .base = TIM8_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM8EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 4,
     .counter32 = false, .main_output = true, .encoder = true},
    {.unit = 12, .base = TIM12_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM12EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 2,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 13, .base = TIM13_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM13EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 14, .base = TIM14_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM14EN_Pos,
     .rcc_enable = kApb1Enable, .rcc_reset = kApb1Reset, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 15, .base = TIM15_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM15EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 2,
     .counter32 = false, .main_output = true, .encoder = false},
    {.unit = 16, .base = TIM16_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM16EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 1,
     .counter32 = false, .main_output = true, .encoder = false},
    {.unit = 17, .base = TIM17_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM17EN_Pos,
     .rcc_enable = kApb2Enable, .rcc_reset = kApb2Reset, .channels = 1,
     .counter32 = false, .main_output = true, .encoder = false},
}};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_tim
