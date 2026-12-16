#pragma once
// A model of the STM32H7 registers the SPI master and the GPIO helper
// touch. CR1, IER and IFCR of SPI, BSRR of GPIO, and LIFCR/HIFCR of DMA call
// into the test (test_stm32_spi_driver.cpp), which logs the order of
// chip-select, SPE and CSTART changes and clears the flags as hardware would.
#include <cstddef>
#include <cstdint>

namespace spi_shim {
enum class Reg : uint8_t { SpiCr1, SpiIer, SpiIfcr, GpioBsrr, DmaLifcr, DmaHifcr };
void write(void *reg, Reg which, uint32_t value);
} // namespace spi_shim

template <spi_shim::Reg kWhich>
struct HookedReg {
    uint32_t value = 0;
    operator uint32_t() const { return value; }
    HookedReg &operator=(uint32_t v)
    {
        spi_shim::write(this, kWhich, v);
        return *this;
    }
};

struct GPIO_TypeDef {
    uint32_t MODER = 0;
    uint32_t OTYPER = 0;
    uint32_t OSPEEDR = 0;
    uint32_t PUPDR = 0;
    uint32_t IDR = 0;
    uint32_t ODR = 0;
    HookedReg<spi_shim::Reg::GpioBsrr> BSRR;
    uint32_t LCKR = 0;
    uint32_t AFR[2] = {0, 0};
};

struct RCC_TypeDef {
    uint32_t AHB1ENR = 0;
    uint32_t AHB4ENR = 0;
    uint32_t APB1LENR = 0;
    uint32_t APB2ENR = 0;
    uint32_t APB1LRSTR = 0;
    uint32_t APB2RSTR = 0;
};

struct SPI_TypeDef {
    HookedReg<spi_shim::Reg::SpiCr1> CR1;
    uint32_t CR2 = 0;
    uint32_t CFG1 = 0;
    uint32_t CFG2 = 0;
    HookedReg<spi_shim::Reg::SpiIer> IER;
    uint32_t SR = 0;
    HookedReg<spi_shim::Reg::SpiIfcr> IFCR;
    uint32_t RESERVED0 = 0;
    uint32_t TXDR = 0;
    uint32_t RESERVED1[3] = {0, 0, 0};
    uint32_t RXDR = 0;
};

struct DMA_Stream_TypeDef {
    uint32_t CR = 0;
    uint32_t NDTR = 0;
    uint32_t PAR = 0;
    uint32_t M0AR = 0;
    uint32_t M1AR = 0;
    uint32_t FCR = 0;
};

struct DMA_TypeDef {
    uint32_t LISR = 0;
    uint32_t HISR = 0;
    HookedReg<spi_shim::Reg::DmaLifcr> LIFCR;
    HookedReg<spi_shim::Reg::DmaHifcr> HIFCR;
};

struct DMAMUX_Channel_TypeDef {
    uint32_t CCR = 0;
};

enum IRQn_Type : int {};

namespace spi_shim {
inline constexpr int kIrqs = 256;
inline constexpr unsigned kPorts = 11;
extern GPIO_TypeDef gpio[kPorts];
extern RCC_TypeDef rcc;
extern uint32_t primask;
extern uint32_t nvic_priority[kIrqs];
extern bool nvic_enabled[kIrqs];
} // namespace spi_shim

#define RCC (&spi_shim::rcc)
#define GPIOA_BASE (reinterpret_cast<uintptr_t>(&spi_shim::gpio[0]))
#define GPIOB_BASE (reinterpret_cast<uintptr_t>(&spi_shim::gpio[1]))

inline uint32_t __get_PRIMASK() { return spi_shim::primask; }
inline void __set_PRIMASK(uint32_t mask) { spi_shim::primask = mask; }
inline void __disable_irq() { spi_shim::primask = 1; }

inline void NVIC_SetPriority(IRQn_Type irq, uint32_t priority) { spi_shim::nvic_priority[irq] = priority; }
inline void NVIC_ClearPendingIRQ(IRQn_Type) {}
inline void NVIC_EnableIRQ(IRQn_Type irq) { spi_shim::nvic_enabled[irq] = true; }
inline void NVIC_DisableIRQ(IRQn_Type irq) { spi_shim::nvic_enabled[irq] = false; }
