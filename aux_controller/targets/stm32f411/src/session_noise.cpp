#include "session_noise.hpp"

#include "core_os/clock.hpp"
#include "stm32_device.h"

namespace aux_f411 {
namespace {

constexpr uint32_t kTempChannel = 18;   // ADC1_IN18, shared with VBAT (VBATE stays 0)
constexpr uint32_t kVrefintChannel = 17;
/// 480 ADC cycles (SMPx = 7): 20 µs at the 24 MHz ADC clock, above the
/// temperature sensor's 10 µs minimum sampling time (DS10314).
constexpr uint32_t kSampleTime = 7;
/// ADCPRE = PCLK2 / 4: 24 MHz from 96 MHz (the ADC's limit is 36 MHz).
constexpr uint32_t kAdcPreDiv4 = 1;
/// The ADC's and the sensor's start-up after power-up (tSTAB 3 µs, the
/// sensor's tSTART 10 µs), with margin.
constexpr int64_t kStartupUs = 20;
constexpr int64_t kConversionTimeoutUs = 100;

void waitUs(int64_t us)
{
    const int64_t end = core_os::nowUs() + us;
    while (core_os::nowUs() < end) {
    }
}

} // namespace

size_t sampleAdcNoise(std::span<uint16_t> out)
{
    RCC->APB2ENR = RCC->APB2ENR | RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;
    ADC->CCR = (ADC->CCR & ~(ADC_CCR_ADCPRE | ADC_CCR_VBATE)) | (kAdcPreDiv4 << ADC_CCR_ADCPRE_Pos) | ADC_CCR_TSVREFE;
    ADC1->SMPR1 = (kSampleTime << ADC_SMPR1_SMP18_Pos) | (kSampleTime << ADC_SMPR1_SMP17_Pos);
    ADC1->SQR1 = 0; // one conversion
    ADC1->CR1 = 0;  // 12-bit, no scan
    ADC1->CR2 = ADC_CR2_ADON;
    waitUs(kStartupUs);

    size_t done = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        ADC1->SQR3 = (i % 2U == 0U) ? kTempChannel : kVrefintChannel;
        ADC1->SR = 0;
        ADC1->CR2 = ADC1->CR2 | ADC_CR2_SWSTART;
        const int64_t end = core_os::nowUs() + kConversionTimeoutUs;
        while ((ADC1->SR & ADC_SR_EOC) == 0U && core_os::nowUs() < end) {
        }
        if ((ADC1->SR & ADC_SR_EOC) == 0U) {
            break;
        }
        out[i] = static_cast<uint16_t>(ADC1->DR);
        ++done;
    }

    ADC1->CR2 = 0;
    ADC->CCR = ADC->CCR & ~ADC_CCR_TSVREFE;
    RCC->APB2ENR = RCC->APB2ENR & ~RCC_APB2ENR_ADC1EN;
    return done;
}

} // namespace aux_f411
