#pragma once
// The driver's register bit names (stm32_tim/tim_regs.hpp) against the CMSIS
// names every TIM v2 line shares, included by each unit table; the table adds
// the checks that differ by line (OCxM's fourth bit).
#include "stm32_device.h"
#include "stm32_tim/tim_regs.hpp"

namespace stm32_tim::regs {

static_assert(kCr1Cen == TIM_CR1_CEN);
static_assert(kCr1Arpe == TIM_CR1_ARPE);
static_assert(kCr1CkdPos == TIM_CR1_CKD_Pos);
static_assert(kEgrUg == TIM_EGR_UG);
static_assert(kCr2Ccpc == TIM_CR2_CCPC);
static_assert(kBdtrMoe == TIM_BDTR_MOE);
static_assert(kSmsEncoderX4 == (TIM_SMCR_SMS_0 | TIM_SMCR_SMS_1));
static_assert(ocModeBits(1, kOcPwm1) == (TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1M_2));
static_assert(ocModeBits(2, kOcForceInactive) == TIM_CCMR1_OC2M_2);
static_assert(ocPreload(1) == TIM_CCMR1_OC1PE && ocPreload(2) == TIM_CCMR1_OC2PE);
static_assert(icInputTi(1) == TIM_CCMR1_CC1S_0 && icInputTi(2) == TIM_CCMR1_CC2S_0);
static_assert(icFilter(1, 15) == TIM_CCMR1_IC1F && icFilter(2, 15) == TIM_CCMR1_IC2F);
static_assert(ccerEnable(1) == TIM_CCER_CC1E && ccerEnable(4) == TIM_CCER_CC4E);
static_assert(ccerMask(3) == (TIM_CCER_CC3E | TIM_CCER_CC3P | TIM_CCER_CC3NE | TIM_CCER_CC3NP));

} // namespace stm32_tim::regs
