// The STM32H72x/73x timers with output or encoder channels (RM0468; ST CMSIS
// stm32h723xx.h IS_TIM_* instance lists). TIM6/7 have no channels. TIM23 and
// TIM24 (APB1H) have no pins on the WeAct's VGT6 package, so they are left
// out until a board with a larger package needs them.
#include "stm32_tim/timer.hpp"

#include <array>

#include "stm32_tim/tim_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_tim {
namespace {

// The driver's own bit names against CMSIS.
static_assert(regs::kCr1Cen == TIM_CR1_CEN);
static_assert(regs::kCr1Arpe == TIM_CR1_ARPE);
static_assert(regs::kCr1CkdPos == TIM_CR1_CKD_Pos);
static_assert(regs::kEgrUg == TIM_EGR_UG);
static_assert(regs::kCr2Ccpc == TIM_CR2_CCPC);
static_assert(regs::kBdtrMoe == TIM_BDTR_MOE);
static_assert(regs::kSmsEncoderX4 == (TIM_SMCR_SMS_0 | TIM_SMCR_SMS_1));
static_assert(regs::ocModeMask(1) == TIM_CCMR1_OC1M);
static_assert(regs::ocModeMask(2) == TIM_CCMR1_OC2M);
static_assert(regs::ocModeBits(1, regs::kOcPwm1) == (TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1M_2));
static_assert(regs::ocModeBits(2, regs::kOcForceInactive) == TIM_CCMR1_OC2M_2);
static_assert(regs::ocPreload(1) == TIM_CCMR1_OC1PE && regs::ocPreload(2) == TIM_CCMR1_OC2PE);
static_assert(regs::icInputTi(1) == TIM_CCMR1_CC1S_0 && regs::icInputTi(2) == TIM_CCMR1_CC2S_0);
static_assert(regs::icFilter(1, 15) == TIM_CCMR1_IC1F && regs::icFilter(2, 15) == TIM_CCMR1_IC2F);
static_assert(regs::ccerEnable(1) == TIM_CCER_CC1E && regs::ccerEnable(4) == TIM_CCER_CC4E);
static_assert(regs::ccerMask(3) == (TIM_CCER_CC3E | TIM_CCER_CC3P | TIM_CCER_CC3NE | TIM_CCER_CC3NP));

constexpr std::array<UnitInfo, 12> kUnits{{
    {.unit = 1, .base = TIM1_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM1EN_Pos, .channels = 4,
     .counter32 = false, .main_output = true, .encoder = true},
    {.unit = 2, .base = TIM2_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM2EN_Pos, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 3, .base = TIM3_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM3EN_Pos, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 4, .base = TIM4_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM4EN_Pos, .channels = 4,
     .counter32 = false, .main_output = false, .encoder = true},
    {.unit = 5, .base = TIM5_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM5EN_Pos, .channels = 4,
     .counter32 = true, .main_output = false, .encoder = true},
    {.unit = 8, .base = TIM8_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM8EN_Pos, .channels = 4,
     .counter32 = false, .main_output = true, .encoder = true},
    {.unit = 12, .base = TIM12_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM12EN_Pos, .channels = 2,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 13, .base = TIM13_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM13EN_Pos, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 14, .base = TIM14_BASE, .bus = Bus::Apb1, .enable_bit = RCC_APB1LENR_TIM14EN_Pos, .channels = 1,
     .counter32 = false, .main_output = false, .encoder = false},
    {.unit = 15, .base = TIM15_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM15EN_Pos, .channels = 2,
     .counter32 = false, .main_output = true, .encoder = false},
    {.unit = 16, .base = TIM16_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM16EN_Pos, .channels = 1,
     .counter32 = false, .main_output = true, .encoder = false},
    {.unit = 17, .base = TIM17_BASE, .bus = Bus::Apb2, .enable_bit = RCC_APB2ENR_TIM17EN_Pos, .channels = 1,
     .counter32 = false, .main_output = true, .encoder = false},
}};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_tim
