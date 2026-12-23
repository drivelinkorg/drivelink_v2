#pragma once
// A model of the STM32H7 registers the GPIO helper and the TIM driver touch:
// plain words in host memory, with the interrupt mask recorded so the tests
// can check which writes ran masked.
#include <cstdint>

struct GPIO_TypeDef {
    uint32_t MODER = 0;
    uint32_t OTYPER = 0;
    uint32_t OSPEEDR = 0;
    uint32_t PUPDR = 0;
    uint32_t IDR = 0;
    uint32_t ODR = 0;
    uint32_t BSRR = 0;
    uint32_t LCKR = 0;
    uint32_t AFR[2] = {0, 0};
};

struct RCC_TypeDef {
    uint32_t CR = 0;
    uint32_t AHB4ENR = 0;
    uint32_t APB4ENR = 0;
    uint32_t APB1LENR = 0;
    uint32_t APB2ENR = 0;
    uint32_t APB1LRSTR = 0;
    uint32_t APB2RSTR = 0;
};

struct SYSCFG_TypeDef {
    uint32_t CCCSR = 0;
};

struct TIM_TypeDef {
    uint32_t CR1 = 0;
    uint32_t CR2 = 0;
    uint32_t SMCR = 0;
    uint32_t DIER = 0;
    uint32_t SR = 0;
    uint32_t EGR = 0;
    uint32_t CCMR1 = 0;
    uint32_t CCMR2 = 0;
    uint32_t CCER = 0;
    uint32_t CNT = 0;
    uint32_t PSC = 0;
    uint32_t ARR = 0;
    uint32_t CCR1 = 0;
    uint32_t CCR2 = 0;
    uint32_t CCR3 = 0;
    uint32_t CCR4 = 0;
    uint32_t BDTR = 0;
};

namespace tim_shim {
inline constexpr unsigned kPorts = 11;
extern GPIO_TypeDef gpio[kPorts];
extern RCC_TypeDef rcc;
extern SYSCFG_TypeDef syscfg;
extern uint32_t primask;
extern unsigned masked_sections; ///< __disable_irq() calls with the mask clear
} // namespace tim_shim

#define RCC (&tim_shim::rcc)
#define SYSCFG (&tim_shim::syscfg)
// Bits as in ST's stm32h723xx.h.
#define RCC_CR_CSION (1U << 7)
#define RCC_APB4ENR_SYSCFGEN (1U << 1)
#define SYSCFG_CCCSR_EN (1U << 0)
#define SYSCFG_CCCSR_CS (1U << 1)
#define SYSCFG_CCCSR_READY (1U << 8)
#define SYSCFG_CCCSR_HSLV (1U << 16)
#define GPIOA_BASE (reinterpret_cast<uintptr_t>(&tim_shim::gpio[0]))
#define GPIOB_BASE (reinterpret_cast<uintptr_t>(&tim_shim::gpio[1]))

inline uint32_t __get_PRIMASK() { return tim_shim::primask; }
inline void __set_PRIMASK(uint32_t mask) { tim_shim::primask = mask; }
inline void __disable_irq()
{
    if (tim_shim::primask == 0) { ++tim_shim::masked_sections; }
    tim_shim::primask = 1;
}
