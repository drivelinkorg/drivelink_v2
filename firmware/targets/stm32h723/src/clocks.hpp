#pragma once

#include <cstdint>

namespace target_stm32h723 {

struct ClockRates {
    uint32_t sysclk_hz = 0u;
    uint32_t cpu_hz = 0u;
    uint32_t hclk_hz = 0u;
    uint32_t pclk1_hz = 0u;
    uint32_t pclk2_hz = 0u;
    uint32_t pclk3_hz = 0u;
    uint32_t pclk4_hz = 0u;
    uint32_t usb_hz = 0u;
    uint32_t spi123_hz = 0u;
    uint32_t spi45_hz = 0u;
    uint32_t i2c1235_hz = 0u;
    uint32_t i2c4_hz = 0u;
    uint32_t usart16910_hz = 0u;
    uint32_t usart234578_hz = 0u;
};

// Configures PWR supply/VOS, Flash wait states, HSE, PLL1, PLL2, bus dividers, and the USB, SPI, I2C and
// USART kernel clocks
// solely from target_stm32h723::kClockPlan. Must tolerate starting from non-reset ROM DFU state.
bool initClocks() noexcept;

// Queries active clock rates from RCC registers at runtime.
ClockRates queryClockRates() noexcept;

}  // namespace target_stm32h723
