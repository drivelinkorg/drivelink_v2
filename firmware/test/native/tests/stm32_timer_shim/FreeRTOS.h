#pragma once
#include <cstdint>

using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = uint32_t;
using TaskHandle_t = const void*;
inline constexpr int pdFALSE = 0;
inline constexpr int pdTRUE = 1;
inline constexpr int tskIDLE_PRIORITY = 0;
#define configMAX_PRIORITIES 32  // as the H723's FreeRTOSConfig.h (multi_controller/D-119)
inline constexpr unsigned configMAX_SYSCALL_INTERRUPT_PRIORITY = 0x50;
inline constexpr unsigned configTICK_RATE_HZ = 100; // as every target

uint32_t __get_BASEPRI();
void __set_BASEPRI_MAX(uint32_t mask);
void portCLEAR_INTERRUPT_MASK_FROM_ISR(uint32_t mask);
inline void __DSB() {}
inline void __ISB() {}
