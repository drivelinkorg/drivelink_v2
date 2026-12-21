#include "clocks.hpp"

#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"
#include "stm32h7xx_ll_pwr.h"
#include "stm32h7xx_ll_rcc.h"
#include "stm32h7xx_ll_system.h"

#include "target_config.hpp"

static_assert(HSE_VALUE == target_stm32h723::kClockPlan.hse_hz,
              "HSE_VALUE must match selected board config");

namespace target_stm32h723 {
namespace {

constexpr uint32_t kWaitLimit = 10'000'000u;

template <typename Predicate>
bool waitUntil(Predicate&& predicate) noexcept {
    for (uint32_t i = 0; i < kWaitLimit; ++i) {
        if (predicate()) {
            return true;
        }
    }
    return false;
}

uint32_t mapPllInputRange(stm32_boot::PllInputRange range) noexcept {
    switch (range) {
        case stm32_boot::PllInputRange::Range1To2MHz:
            return LL_RCC_PLLINPUTRANGE_1_2;
        case stm32_boot::PllInputRange::Range2To4MHz:
            return LL_RCC_PLLINPUTRANGE_2_4;
        case stm32_boot::PllInputRange::Range4To8MHz:
            return LL_RCC_PLLINPUTRANGE_4_8;
        case stm32_boot::PllInputRange::Range8To16MHz:
        default:
            return LL_RCC_PLLINPUTRANGE_8_16;
    }
}

uint32_t mapPllVcoRange(stm32_boot::PllVcoRange range) noexcept {
    return (range == stm32_boot::PllVcoRange::Medium150To420MHz) ? LL_RCC_PLLVCORANGE_MEDIUM
                                                                 : LL_RCC_PLLVCORANGE_WIDE;
}

uint32_t mapSysClkDiv(uint16_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_SYSCLK_DIV_1;
        case 2u:
            return LL_RCC_SYSCLK_DIV_2;
        case 4u:
            return LL_RCC_SYSCLK_DIV_4;
        case 8u:
            return LL_RCC_SYSCLK_DIV_8;
        case 16u:
            return LL_RCC_SYSCLK_DIV_16;
        case 64u:
            return LL_RCC_SYSCLK_DIV_64;
        case 128u:
            return LL_RCC_SYSCLK_DIV_128;
        case 256u:
            return LL_RCC_SYSCLK_DIV_256;
        case 512u:
        default:
            return LL_RCC_SYSCLK_DIV_512;
    }
}

uint32_t mapAhbDiv(uint16_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_AHB_DIV_1;
        case 2u:
            return LL_RCC_AHB_DIV_2;
        case 4u:
            return LL_RCC_AHB_DIV_4;
        case 8u:
            return LL_RCC_AHB_DIV_8;
        case 16u:
            return LL_RCC_AHB_DIV_16;
        case 64u:
            return LL_RCC_AHB_DIV_64;
        case 128u:
            return LL_RCC_AHB_DIV_128;
        case 256u:
            return LL_RCC_AHB_DIV_256;
        case 512u:
        default:
            return LL_RCC_AHB_DIV_512;
    }
}

uint32_t mapApb1Div(uint8_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_APB1_DIV_1;
        case 2u:
            return LL_RCC_APB1_DIV_2;
        case 4u:
            return LL_RCC_APB1_DIV_4;
        case 8u:
            return LL_RCC_APB1_DIV_8;
        case 16u:
        default:
            return LL_RCC_APB1_DIV_16;
    }
}

uint32_t mapApb2Div(uint8_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_APB2_DIV_1;
        case 2u:
            return LL_RCC_APB2_DIV_2;
        case 4u:
            return LL_RCC_APB2_DIV_4;
        case 8u:
            return LL_RCC_APB2_DIV_8;
        case 16u:
        default:
            return LL_RCC_APB2_DIV_16;
    }
}

uint32_t mapApb3Div(uint8_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_APB3_DIV_1;
        case 2u:
            return LL_RCC_APB3_DIV_2;
        case 4u:
            return LL_RCC_APB3_DIV_4;
        case 8u:
            return LL_RCC_APB3_DIV_8;
        case 16u:
        default:
            return LL_RCC_APB3_DIV_16;
    }
}

uint32_t mapApb4Div(uint8_t div) noexcept {
    switch (div) {
        case 1u:
            return LL_RCC_APB4_DIV_1;
        case 2u:
            return LL_RCC_APB4_DIV_2;
        case 4u:
            return LL_RCC_APB4_DIV_4;
        case 8u:
            return LL_RCC_APB4_DIV_8;
        case 16u:
        default:
            return LL_RCC_APB4_DIV_16;
    }
}

uint32_t mapFlashLatency(uint8_t ws) noexcept {
    switch (ws) {
        case 0u:
            return LL_FLASH_LATENCY_0;
        case 1u:
            return LL_FLASH_LATENCY_1;
        case 2u:
            return LL_FLASH_LATENCY_2;
        case 3u:
            return LL_FLASH_LATENCY_3;
        case 4u:
            return LL_FLASH_LATENCY_4;
        case 5u:
            return LL_FLASH_LATENCY_5;
        case 6u:
            return LL_FLASH_LATENCY_6;
        case 7u:
        default:
            return LL_FLASH_LATENCY_7;
    }
}

uint32_t mapFlashDelay(uint8_t wrhighfreq) noexcept {
    switch (wrhighfreq) {
        case 0u:
            return LL_FLASH_PROGRAMMING_DELAY_0;
        case 1u:
            return LL_FLASH_PROGRAMMING_DELAY_1;
        case 2u:
            return LL_FLASH_PROGRAMMING_DELAY_2;
        case 3u:
        default:
            return LL_FLASH_PROGRAMMING_DELAY_3;
    }
}

uint32_t mapVoltageScale(stm32_boot::VoltageScale vos) noexcept {
    switch (vos) {
        case stm32_boot::VoltageScale::Vos3:
            return LL_PWR_REGU_VOLTAGE_SCALE3;
        case stm32_boot::VoltageScale::Vos2:
            return LL_PWR_REGU_VOLTAGE_SCALE2;
        case stm32_boot::VoltageScale::Vos1:
            return LL_PWR_REGU_VOLTAGE_SCALE1;
        case stm32_boot::VoltageScale::Vos0:
        default:
            return LL_PWR_REGU_VOLTAGE_SCALE0;
    }
}

uint32_t mapUsbClockSource(stm32_boot::UsbClockSource src) noexcept {
    switch (src) {
        case stm32_boot::UsbClockSource::Pll1Q:
            return LL_RCC_USB_CLKSOURCE_PLL1Q;
        case stm32_boot::UsbClockSource::Pll3Q:
            return LL_RCC_USB_CLKSOURCE_PLL3Q;
        case stm32_boot::UsbClockSource::Hsi48:
            return LL_RCC_USB_CLKSOURCE_HSI48;
        case stm32_boot::UsbClockSource::Disabled:
        default:
            return LL_RCC_USB_CLKSOURCE_DISABLE;
    }
}

uint32_t mapSpi123Source(stm32_boot::Spi123ClockSource src) noexcept {
    switch (src) {
        case stm32_boot::Spi123ClockSource::Pll2P:
            return LL_RCC_SPI123_CLKSOURCE_PLL2P;
        case stm32_boot::Spi123ClockSource::Pll3P:
            return LL_RCC_SPI123_CLKSOURCE_PLL3P;
        case stm32_boot::Spi123ClockSource::I2sCkin:
            return LL_RCC_SPI123_CLKSOURCE_I2S_CKIN;
        case stm32_boot::Spi123ClockSource::PerCk:
            return LL_RCC_SPI123_CLKSOURCE_CLKP;
        case stm32_boot::Spi123ClockSource::Pll1Q:
        default:
            return LL_RCC_SPI123_CLKSOURCE_PLL1Q;
    }
}

uint32_t mapSpi45Source(stm32_boot::Spi45ClockSource src) noexcept {
    switch (src) {
        case stm32_boot::Spi45ClockSource::Pll2Q:
            return LL_RCC_SPI45_CLKSOURCE_PLL2Q;
        case stm32_boot::Spi45ClockSource::Pll3Q:
            return LL_RCC_SPI45_CLKSOURCE_PLL3Q;
        case stm32_boot::Spi45ClockSource::Hsi:
            return LL_RCC_SPI45_CLKSOURCE_HSI;
        case stm32_boot::Spi45ClockSource::Csi:
            return LL_RCC_SPI45_CLKSOURCE_CSI;
        case stm32_boot::Spi45ClockSource::Hse:
            return LL_RCC_SPI45_CLKSOURCE_HSE;
        case stm32_boot::Spi45ClockSource::Pclk2:
        default:
            return LL_RCC_SPI45_CLKSOURCE_PCLK2;
    }
}

uint32_t mapI2c1235Source(stm32_boot::I2c1235ClockSource src) noexcept {
    switch (src) {
        case stm32_boot::I2c1235ClockSource::Pll3R:
            return LL_RCC_I2C1235_CLKSOURCE_PLL3R;
        case stm32_boot::I2c1235ClockSource::Hsi:
            return LL_RCC_I2C1235_CLKSOURCE_HSI;
        case stm32_boot::I2c1235ClockSource::Csi:
            return LL_RCC_I2C1235_CLKSOURCE_CSI;
        case stm32_boot::I2c1235ClockSource::Pclk1:
        default:
            return LL_RCC_I2C1235_CLKSOURCE_PCLK1;
    }
}

uint32_t mapI2c4Source(stm32_boot::I2c4ClockSource src) noexcept {
    switch (src) {
        case stm32_boot::I2c4ClockSource::Pll3R:
            return LL_RCC_I2C4_CLKSOURCE_PLL3R;
        case stm32_boot::I2c4ClockSource::Hsi:
            return LL_RCC_I2C4_CLKSOURCE_HSI;
        case stm32_boot::I2c4ClockSource::Csi:
            return LL_RCC_I2C4_CLKSOURCE_CSI;
        case stm32_boot::I2c4ClockSource::Pclk4:
        default:
            return LL_RCC_I2C4_CLKSOURCE_PCLK4;
    }
}

uint32_t mapUsart16910Source(stm32_boot::UsartClockSource src) noexcept {
    switch (src) {
        case stm32_boot::UsartClockSource::Pll2Q: return LL_RCC_USART16910_CLKSOURCE_PLL2Q;
        case stm32_boot::UsartClockSource::Pll3Q: return LL_RCC_USART16910_CLKSOURCE_PLL3Q;
        case stm32_boot::UsartClockSource::Hsi: return LL_RCC_USART16910_CLKSOURCE_HSI;
        case stm32_boot::UsartClockSource::Csi: return LL_RCC_USART16910_CLKSOURCE_CSI;
        case stm32_boot::UsartClockSource::Pclk:
        default: return LL_RCC_USART16910_CLKSOURCE_PCLK2;
    }
}

uint32_t mapUsart234578Source(stm32_boot::UsartClockSource src) noexcept {
    switch (src) {
        case stm32_boot::UsartClockSource::Pll2Q: return LL_RCC_USART234578_CLKSOURCE_PLL2Q;
        case stm32_boot::UsartClockSource::Pll3Q: return LL_RCC_USART234578_CLKSOURCE_PLL3Q;
        case stm32_boot::UsartClockSource::Hsi: return LL_RCC_USART234578_CLKSOURCE_HSI;
        case stm32_boot::UsartClockSource::Csi: return LL_RCC_USART234578_CLKSOURCE_CSI;
        case stm32_boot::UsartClockSource::Pclk:
        default: return LL_RCC_USART234578_CLKSOURCE_PCLK1;
    }
}

}  // namespace

bool initClocks() noexcept {
    static_assert(kClockSummary.valid, "Clock plan must validate at compile time");

    // 1. Move system clock to HSI and wait before touching PLLs/dividers (ROM DFU safety).
    LL_RCC_HSI_Enable();
    if (!waitUntil([]() { return LL_RCC_HSI_IsReady() != 0u; })) {
        return false;
    }

    LL_RCC_SetSysClkSource(LL_RCC_SYS_CLKSOURCE_HSI);
    if (!waitUntil([]() { return LL_RCC_GetSysClkSource() == LL_RCC_SYS_CLKSOURCE_STATUS_HSI; })) {
        return false;
    }

    // Reset bus dividers to safe /1 while at 64 MHz HSI.
    LL_RCC_SetSysPrescaler(LL_RCC_SYSCLK_DIV_1);
    LL_RCC_SetAHBPrescaler(LL_RCC_AHB_DIV_1);
    LL_RCC_SetAPB1Prescaler(LL_RCC_APB1_DIV_1);
    LL_RCC_SetAPB2Prescaler(LL_RCC_APB2_DIV_1);
    LL_RCC_SetAPB3Prescaler(LL_RCC_APB3_DIV_1);
    LL_RCC_SetAPB4Prescaler(LL_RCC_APB4_DIV_1);

    // Ensure USB peripheral clock is off (in case ROM DFU enabled it) before changing PLL/USBSEL.
    LL_AHB1_GRP1_DisableClock(LL_AHB1_GRP1_PERIPH_USB1OTGHS);
#if defined(USB2_OTG_HS)
    LL_AHB1_GRP1_DisableClock(LL_AHB1_GRP1_PERIPH_USB2OTGHS);
#endif
    LL_RCC_SetUSBClockSource(LL_RCC_USB_CLKSOURCE_DISABLE);

    // Disable all PLLs and wait for unlock before reconfiguring.
    LL_RCC_PLL1_Disable();
    LL_RCC_PLL2_Disable();
    LL_RCC_PLL3_Disable();
    LL_RCC_HSI48_Disable();
    if (!waitUntil([]() {
            return (LL_RCC_PLL1_IsReady() == 0u) && (LL_RCC_PLL2_IsReady() == 0u) &&
                   (LL_RCC_PLL3_IsReady() == 0u);
        })) {
        return false;
    }
    LL_RCC_HSE_Disable();

    // 2. PWR supply setting (write-once per POR; accept matching ROM value).
    if (LL_PWR_GetSupply() != LL_PWR_LDO_SUPPLY) {
        LL_PWR_ConfigSupply(LL_PWR_LDO_SUPPLY);
    }
    if (!waitUntil([]() { return LL_PWR_IsActiveFlag_ACTVOS() != 0u; })) {
        return false;
    }
    if ((PWR->CR3 & PWR_CR3_LDOEN) != PWR_CR3_LDOEN || (PWR->CR3 & PWR_CR3_BYPASS) != 0u) {
        return false;
    }

    // 3. Voltage scaling before raising frequencies.
    LL_PWR_SetRegulVoltageScaling(mapVoltageScale(kClockPlan.vos));
    if (!waitUntil([]() { return LL_PWR_IsActiveFlag_VOS() != 0u; })) {
        return false;
    }

    // 4. Flash latency and WRHIGHFREQ derived from the validated AXI clock and VOS.
    const uint32_t target_ws = mapFlashLatency(kClockSummary.flash.wait_states);
    const uint32_t target_delay = mapFlashDelay(kClockSummary.flash.wrhighfreq);
    LL_FLASH_SetLatency(target_ws);
    LL_FLASH_SetProgrammingDelay(target_delay);
    if (!waitUntil([target_ws, target_delay]() {
            return (LL_FLASH_GetLatency() == target_ws) &&
                   (LL_FLASH_GetProgrammingDelay() == target_delay);
        })) {
        return false;
    }

    // 5. Start external HSE crystal.
    LL_RCC_HSE_DisableBypass();
    LL_RCC_HSE_Enable();
    if (!waitUntil([]() { return LL_RCC_HSE_IsReady() != 0u; })) {
        return false;
    }

    // 6. Configure and lock PLL1 from kClockPlan.
    LL_RCC_PLL_SetSource(LL_RCC_PLLSOURCE_HSE);
    LL_RCC_PLL1_SetVCOInputRange(mapPllInputRange(kClockPlan.pll1.input_range));
    LL_RCC_PLL1_SetVCOOutputRange(mapPllVcoRange(kClockPlan.pll1.vco_range));
    LL_RCC_PLL1_SetM(kClockPlan.pll1.m);
    LL_RCC_PLL1_SetN(kClockPlan.pll1.n);
    LL_RCC_PLL1_SetP(kClockPlan.pll1.p);
    LL_RCC_PLL1_SetQ(kClockPlan.pll1.q);
    LL_RCC_PLL1_SetR(kClockPlan.pll1.r);
    LL_RCC_PLL1FRACN_Disable();
    if (kClockPlan.pll1.p_en) {
        LL_RCC_PLL1P_Enable();
    } else {
        LL_RCC_PLL1P_Disable();
    }
    if (kClockPlan.pll1.q_en) {
        LL_RCC_PLL1Q_Enable();
    } else {
        LL_RCC_PLL1Q_Disable();
    }
    if (kClockPlan.pll1.r_en) {
        LL_RCC_PLL1R_Enable();
    } else {
        LL_RCC_PLL1R_Disable();
    }

    LL_RCC_PLL1_Enable();
    if (!waitUntil([]() { return LL_RCC_PLL1_IsReady() != 0u; })) {
        return false;
    }

    // 6b. PLL2 (multi_controller/D-163), from the same HSE source, when the plan runs it.
    if (kClockPlan.pll2.enabled) {
        LL_RCC_PLL2_SetVCOInputRange(mapPllInputRange(kClockPlan.pll2.input_range));
        LL_RCC_PLL2_SetVCOOutputRange(mapPllVcoRange(kClockPlan.pll2.vco_range));
        LL_RCC_PLL2_SetM(kClockPlan.pll2.m);
        LL_RCC_PLL2_SetN(kClockPlan.pll2.n);
        LL_RCC_PLL2_SetP(kClockPlan.pll2.p);
        LL_RCC_PLL2_SetQ(kClockPlan.pll2.q);
        LL_RCC_PLL2_SetR(kClockPlan.pll2.r);
        LL_RCC_PLL2FRACN_Disable();
        if (kClockPlan.pll2.p_en) {
            LL_RCC_PLL2P_Enable();
        } else {
            LL_RCC_PLL2P_Disable();
        }
        if (kClockPlan.pll2.q_en) {
            LL_RCC_PLL2Q_Enable();
        } else {
            LL_RCC_PLL2Q_Disable();
        }
        if (kClockPlan.pll2.r_en) {
            LL_RCC_PLL2R_Enable();
        } else {
            LL_RCC_PLL2R_Disable();
        }
        LL_RCC_PLL2_Enable();
        if (!waitUntil([]() { return LL_RCC_PLL2_IsReady() != 0u; })) {
            return false;
        }
    }

    // 7. Program all domain dividers BEFORE switching SYSCLK to PLL1.
    LL_RCC_SetSysPrescaler(mapSysClkDiv(kClockPlan.dividers.d1cpre));
    LL_RCC_SetAHBPrescaler(mapAhbDiv(kClockPlan.dividers.hpre));
    LL_RCC_SetAPB1Prescaler(mapApb1Div(kClockPlan.dividers.d2ppre1));
    LL_RCC_SetAPB2Prescaler(mapApb2Div(kClockPlan.dividers.d2ppre2));
    LL_RCC_SetAPB3Prescaler(mapApb3Div(kClockPlan.dividers.d1ppre));
    LL_RCC_SetAPB4Prescaler(mapApb4Div(kClockPlan.dividers.d3ppre));
    __DSB();

    // 8. Switch SYSCLK to PLL1.
    LL_RCC_SetSysClkSource(LL_RCC_SYS_CLKSOURCE_PLL1);
    if (!waitUntil([]() { return LL_RCC_GetSysClkSource() == LL_RCC_SYS_CLKSOURCE_STATUS_PLL1; })) {
        return false;
    }

    // 9. Select USB kernel clock source (48 MHz from PLL1Q).
    LL_RCC_SetUSBClockSource(mapUsbClockSource(kClockPlan.usb_source));

    // 10. SPI, I2C and USART kernel clocks (SPI123SEL = pll2_p, SPI45SEL = pll2_q).
    // No SPI, I2C or USART unit runs yet, so switching their kernel clocks is safe.
    LL_RCC_SetSPIClockSource(mapSpi123Source(kClockPlan.kernel.spi123));
    LL_RCC_SetSPIClockSource(mapSpi45Source(kClockPlan.kernel.spi45));
    LL_RCC_SetI2CClockSource(mapI2c1235Source(kClockPlan.kernel.i2c1235));
    LL_RCC_SetI2CClockSource(mapI2c4Source(kClockPlan.kernel.i2c4));
    LL_RCC_SetUSARTClockSource(mapUsart16910Source(kClockPlan.kernel.usart16910));
    LL_RCC_SetUSARTClockSource(mapUsart234578Source(kClockPlan.kernel.usart234578));

    SystemCoreClockUpdate();
    const ClockRates actual = queryClockRates();
    return (SystemCoreClock == kClockSummary.cpu_hz) &&
           (actual.cpu_hz == kClockSummary.cpu_hz) &&
           (actual.hclk_hz == kClockSummary.axi_hz) &&
           (actual.pclk1_hz == kClockSummary.apb1_hz) &&
           (actual.pclk2_hz == kClockSummary.apb2_hz) &&
           (actual.pclk3_hz == kClockSummary.apb3_hz) &&
           (actual.pclk4_hz == kClockSummary.apb4_hz) &&
           (actual.usb_hz == kClockSummary.usb_hz) &&
           (actual.spi123_hz == kClockSummary.spi123_hz) &&
           (actual.spi45_hz == kClockSummary.spi45_hz) &&
           (actual.i2c1235_hz == kClockSummary.i2c1235_hz) &&
           (actual.i2c4_hz == kClockSummary.i2c4_hz) &&
           (actual.usart16910_hz == kClockSummary.usart16910_hz) &&
           (actual.usart234578_hz == kClockSummary.usart234578_hz);
}

ClockRates queryClockRates() noexcept {
    LL_RCC_ClocksTypeDef clocks{};
    LL_RCC_GetSystemClocksFreq(&clocks);

    const uint32_t d1cpre_shift =
        D1CorePrescTable[(RCC->D1CFGR & RCC_D1CFGR_D1CPRE) >> RCC_D1CFGR_D1CPRE_Pos] & 0x1Fu;

    ClockRates rates{};
    rates.sysclk_hz = clocks.SYSCLK_Frequency;
    rates.cpu_hz = clocks.SYSCLK_Frequency >> d1cpre_shift;
    rates.hclk_hz = clocks.HCLK_Frequency;
    rates.pclk1_hz = clocks.PCLK1_Frequency;
    rates.pclk2_hz = clocks.PCLK2_Frequency;
    rates.pclk3_hz = clocks.PCLK3_Frequency;
    rates.pclk4_hz = clocks.PCLK4_Frequency;
    rates.usb_hz = LL_RCC_GetUSBClockFreq(LL_RCC_USB_CLKSOURCE);
    rates.spi123_hz = LL_RCC_GetSPIClockFreq(LL_RCC_SPI123_CLKSOURCE);
    rates.spi45_hz = LL_RCC_GetSPIClockFreq(LL_RCC_SPI45_CLKSOURCE);
    rates.i2c1235_hz = LL_RCC_GetI2CClockFreq(LL_RCC_I2C1235_CLKSOURCE);
    rates.i2c4_hz = LL_RCC_GetI2CClockFreq(LL_RCC_I2C4_CLKSOURCE);
    rates.usart16910_hz = LL_RCC_GetUSARTClockFreq(LL_RCC_USART16910_CLKSOURCE);
    rates.usart234578_hz = LL_RCC_GetUSARTClockFreq(LL_RCC_USART234578_CLKSOURCE);
    return rates;
}

}  // namespace target_stm32h723
