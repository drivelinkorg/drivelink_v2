#pragma once

// The H723's FreeRTOS task priorities (multi_controller/D-119). Loops take 1..20 one to one,
// as the loop `priority` param allows; the infrastructure sits above them and
// the setup and service tasks below most of them.

#include "FreeRTOS.h"

namespace stm32_core_os::priority {

inline constexpr UBaseType_t kWatchdog = 31;     ///< the supervisor
inline constexpr UBaseType_t kTimerService = 30; ///< TIM5 callback dispatch
inline constexpr UBaseType_t kUsb = 26;          ///< TinyUSB device task
inline constexpr UBaseType_t kLink = 25;         ///< link_rx and link_tx
inline constexpr UBaseType_t kMaxPeriodic = 20;  ///< the highest loop priority
inline constexpr UBaseType_t kConfig = 4;        ///< core_cfg
inline constexpr UBaseType_t kDiag = 3;          ///< the diag Reporter
inline constexpr UBaseType_t kMain = 2;          ///< h723_main: setup, LED and key

static_assert(configMAX_PRIORITIES == 32 && kWatchdog == configMAX_PRIORITIES - 1);
static_assert(kMaxPeriodic < kLink && kLink < kUsb && kUsb < kTimerService && kTimerService < kWatchdog);

} // namespace stm32_core_os::priority
