#include "clocks.hpp"

#include <cstddef>
#include <utility>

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

/// The row of `table` for a value of the clock plan. A value without a row fails the build.
template <typename Row, size_t N, typename Key>
consteval const Row& rowOf(const Row (&table)[N], Key key) {
    for (const Row& row : table) {
        if (row.key == key) {
            return row;
        }
    }
    std::unreachable();  // evaluated at compile time only, where reaching this is an error
}

template <typename Key>
struct Choice {
    Key key;
    uint32_t ll;  ///< the LL driver's value
};

using stm32_boot::PllInputRange;
constexpr Choice<PllInputRange> kPllInputRanges[] = {
    {PllInputRange::Range1To2MHz, LL_RCC_PLLINPUTRANGE_1_2},
    {PllInputRange::Range2To4MHz, LL_RCC_PLLINPUTRANGE_2_4},
    {PllInputRange::Range4To8MHz, LL_RCC_PLLINPUTRANGE_4_8},
    {PllInputRange::Range8To16MHz, LL_RCC_PLLINPUTRANGE_8_16},
};

using stm32_boot::PllVcoRange;
constexpr Choice<PllVcoRange> kPllVcoRanges[] = {
    {PllVcoRange::Medium150To420MHz, LL_RCC_PLLVCORANGE_MEDIUM},
    {PllVcoRange::Wide192To836MHz, LL_RCC_PLLVCORANGE_WIDE},
};

struct CoreDivider {
    uint16_t key;
    uint32_t sysclk;
    uint32_t ahb;
};
constexpr CoreDivider kCoreDividers[] = {
    {1u, LL_RCC_SYSCLK_DIV_1, LL_RCC_AHB_DIV_1},
    {2u, LL_RCC_SYSCLK_DIV_2, LL_RCC_AHB_DIV_2},
    {4u, LL_RCC_SYSCLK_DIV_4, LL_RCC_AHB_DIV_4},
    {8u, LL_RCC_SYSCLK_DIV_8, LL_RCC_AHB_DIV_8},
    {16u, LL_RCC_SYSCLK_DIV_16, LL_RCC_AHB_DIV_16},
    {64u, LL_RCC_SYSCLK_DIV_64, LL_RCC_AHB_DIV_64},
    {128u, LL_RCC_SYSCLK_DIV_128, LL_RCC_AHB_DIV_128},
    {256u, LL_RCC_SYSCLK_DIV_256, LL_RCC_AHB_DIV_256},
    {512u, LL_RCC_SYSCLK_DIV_512, LL_RCC_AHB_DIV_512},
};

struct ApbDivider {
    uint8_t key;
    uint32_t apb1;
    uint32_t apb2;
    uint32_t apb3;
    uint32_t apb4;
};
constexpr ApbDivider kApbDividers[] = {
    {1u, LL_RCC_APB1_DIV_1, LL_RCC_APB2_DIV_1, LL_RCC_APB3_DIV_1, LL_RCC_APB4_DIV_1},
    {2u, LL_RCC_APB1_DIV_2, LL_RCC_APB2_DIV_2, LL_RCC_APB3_DIV_2, LL_RCC_APB4_DIV_2},
    {4u, LL_RCC_APB1_DIV_4, LL_RCC_APB2_DIV_4, LL_RCC_APB3_DIV_4, LL_RCC_APB4_DIV_4},
    {8u, LL_RCC_APB1_DIV_8, LL_RCC_APB2_DIV_8, LL_RCC_APB3_DIV_8, LL_RCC_APB4_DIV_8},
    {16u, LL_RCC_APB1_DIV_16, LL_RCC_APB2_DIV_16, LL_RCC_APB3_DIV_16, LL_RCC_APB4_DIV_16},
};

constexpr Choice<uint8_t> kFlashLatencies[] = {
    {0u, LL_FLASH_LATENCY_0}, {1u, LL_FLASH_LATENCY_1}, {2u, LL_FLASH_LATENCY_2}, {3u, LL_FLASH_LATENCY_3},
    {4u, LL_FLASH_LATENCY_4}, {5u, LL_FLASH_LATENCY_5}, {6u, LL_FLASH_LATENCY_6}, {7u, LL_FLASH_LATENCY_7},
};

constexpr Choice<uint8_t> kFlashDelays[] = {
    {0u, LL_FLASH_PROGRAMMING_DELAY_0},
    {1u, LL_FLASH_PROGRAMMING_DELAY_1},
    {2u, LL_FLASH_PROGRAMMING_DELAY_2},
    {3u, LL_FLASH_PROGRAMMING_DELAY_3},
};

using stm32_boot::VoltageScale;
constexpr Choice<VoltageScale> kVoltageScales[] = {
    {VoltageScale::Vos3, LL_PWR_REGU_VOLTAGE_SCALE3},
    {VoltageScale::Vos2, LL_PWR_REGU_VOLTAGE_SCALE2},
    {VoltageScale::Vos1, LL_PWR_REGU_VOLTAGE_SCALE1},
    {VoltageScale::Vos0, LL_PWR_REGU_VOLTAGE_SCALE0},
};

using stm32_boot::UsbClockSource;
constexpr Choice<UsbClockSource> kUsbSources[] = {
    {UsbClockSource::Disabled, LL_RCC_USB_CLKSOURCE_DISABLE},
    {UsbClockSource::Pll1Q, LL_RCC_USB_CLKSOURCE_PLL1Q},
    {UsbClockSource::Pll3Q, LL_RCC_USB_CLKSOURCE_PLL3Q},
    {UsbClockSource::Hsi48, LL_RCC_USB_CLKSOURCE_HSI48},
};

using stm32_boot::Spi123ClockSource;
constexpr Choice<Spi123ClockSource> kSpi123Sources[] = {
    {Spi123ClockSource::Pll1Q, LL_RCC_SPI123_CLKSOURCE_PLL1Q},
    {Spi123ClockSource::Pll2P, LL_RCC_SPI123_CLKSOURCE_PLL2P},
    {Spi123ClockSource::Pll3P, LL_RCC_SPI123_CLKSOURCE_PLL3P},
    {Spi123ClockSource::I2sCkin, LL_RCC_SPI123_CLKSOURCE_I2S_CKIN},
    {Spi123ClockSource::PerCk, LL_RCC_SPI123_CLKSOURCE_CLKP},
};

using stm32_boot::Spi45ClockSource;
constexpr Choice<Spi45ClockSource> kSpi45Sources[] = {
    {Spi45ClockSource::Pclk2, LL_RCC_SPI45_CLKSOURCE_PCLK2},
    {Spi45ClockSource::Pll2Q, LL_RCC_SPI45_CLKSOURCE_PLL2Q},
    {Spi45ClockSource::Pll3Q, LL_RCC_SPI45_CLKSOURCE_PLL3Q},
    {Spi45ClockSource::Hsi, LL_RCC_SPI45_CLKSOURCE_HSI},
    {Spi45ClockSource::Csi, LL_RCC_SPI45_CLKSOURCE_CSI},
    {Spi45ClockSource::Hse, LL_RCC_SPI45_CLKSOURCE_HSE},
};

using stm32_boot::I2c1235ClockSource;
constexpr Choice<I2c1235ClockSource> kI2c1235Sources[] = {
    {I2c1235ClockSource::Pclk1, LL_RCC_I2C1235_CLKSOURCE_PCLK1},
    {I2c1235ClockSource::Pll3R, LL_RCC_I2C1235_CLKSOURCE_PLL3R},
    {I2c1235ClockSource::Hsi, LL_RCC_I2C1235_CLKSOURCE_HSI},
    {I2c1235ClockSource::Csi, LL_RCC_I2C1235_CLKSOURCE_CSI},
};

using stm32_boot::I2c4ClockSource;
constexpr Choice<I2c4ClockSource> kI2c4Sources[] = {
    {I2c4ClockSource::Pclk4, LL_RCC_I2C4_CLKSOURCE_PCLK4},
    {I2c4ClockSource::Pll3R, LL_RCC_I2C4_CLKSOURCE_PLL3R},
    {I2c4ClockSource::Hsi, LL_RCC_I2C4_CLKSOURCE_HSI},
    {I2c4ClockSource::Csi, LL_RCC_I2C4_CLKSOURCE_CSI},
};

using stm32_boot::UsartClockSource;
struct UsartSource {
    UsartClockSource key;
    uint32_t usart16910;
    uint32_t usart234578;
};
constexpr UsartSource kUsartSources[] = {
    {UsartClockSource::Pclk, LL_RCC_USART16910_CLKSOURCE_PCLK2, LL_RCC_USART234578_CLKSOURCE_PCLK1},
    {UsartClockSource::Pll2Q, LL_RCC_USART16910_CLKSOURCE_PLL2Q, LL_RCC_USART234578_CLKSOURCE_PLL2Q},
    {UsartClockSource::Pll3Q, LL_RCC_USART16910_CLKSOURCE_PLL3Q, LL_RCC_USART234578_CLKSOURCE_PLL3Q},
    {UsartClockSource::Hsi, LL_RCC_USART16910_CLKSOURCE_HSI, LL_RCC_USART234578_CLKSOURCE_HSI},
    {UsartClockSource::Csi, LL_RCC_USART16910_CLKSOURCE_CSI, LL_RCC_USART234578_CLKSOURCE_CSI},
};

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
    LL_PWR_SetRegulVoltageScaling(rowOf(kVoltageScales, kClockPlan.vos).ll);
    if (!waitUntil([]() { return LL_PWR_IsActiveFlag_VOS() != 0u; })) {
        return false;
    }

    // 4. Flash latency and WRHIGHFREQ derived from the validated AXI clock and VOS.
    const uint32_t target_ws = rowOf(kFlashLatencies, kClockSummary.flash.wait_states).ll;
    const uint32_t target_delay = rowOf(kFlashDelays, kClockSummary.flash.wrhighfreq).ll;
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
    LL_RCC_PLL1_SetVCOInputRange(rowOf(kPllInputRanges, kClockPlan.pll1.input_range).ll);
    LL_RCC_PLL1_SetVCOOutputRange(rowOf(kPllVcoRanges, kClockPlan.pll1.vco_range).ll);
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
        LL_RCC_PLL2_SetVCOInputRange(rowOf(kPllInputRanges, kClockPlan.pll2.input_range).ll);
        LL_RCC_PLL2_SetVCOOutputRange(rowOf(kPllVcoRanges, kClockPlan.pll2.vco_range).ll);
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
    LL_RCC_SetSysPrescaler(rowOf(kCoreDividers, kClockPlan.dividers.d1cpre).sysclk);
    LL_RCC_SetAHBPrescaler(rowOf(kCoreDividers, kClockPlan.dividers.hpre).ahb);
    LL_RCC_SetAPB1Prescaler(rowOf(kApbDividers, kClockPlan.dividers.d2ppre1).apb1);
    LL_RCC_SetAPB2Prescaler(rowOf(kApbDividers, kClockPlan.dividers.d2ppre2).apb2);
    LL_RCC_SetAPB3Prescaler(rowOf(kApbDividers, kClockPlan.dividers.d1ppre).apb3);
    LL_RCC_SetAPB4Prescaler(rowOf(kApbDividers, kClockPlan.dividers.d3ppre).apb4);
    __DSB();

    // 8. Switch SYSCLK to PLL1.
    LL_RCC_SetSysClkSource(LL_RCC_SYS_CLKSOURCE_PLL1);
    if (!waitUntil([]() { return LL_RCC_GetSysClkSource() == LL_RCC_SYS_CLKSOURCE_STATUS_PLL1; })) {
        return false;
    }

    // 9. Select USB kernel clock source (48 MHz from PLL1Q).
    LL_RCC_SetUSBClockSource(rowOf(kUsbSources, kClockPlan.usb_source).ll);

    // 10. SPI, I2C and USART kernel clocks (SPI123SEL = pll2_p, SPI45SEL = pll2_q).
    // No SPI, I2C or USART unit runs yet, so switching their kernel clocks is safe.
    LL_RCC_SetSPIClockSource(rowOf(kSpi123Sources, kClockPlan.kernel.spi123).ll);
    LL_RCC_SetSPIClockSource(rowOf(kSpi45Sources, kClockPlan.kernel.spi45).ll);
    LL_RCC_SetI2CClockSource(rowOf(kI2c1235Sources, kClockPlan.kernel.i2c1235).ll);
    LL_RCC_SetI2CClockSource(rowOf(kI2c4Sources, kClockPlan.kernel.i2c4).ll);
    LL_RCC_SetUSARTClockSource(rowOf(kUsartSources, kClockPlan.kernel.usart16910).usart16910);
    LL_RCC_SetUSARTClockSource(rowOf(kUsartSources, kClockPlan.kernel.usart234578).usart234578);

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
