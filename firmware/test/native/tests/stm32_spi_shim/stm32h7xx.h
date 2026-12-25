#pragma once
// A model of the STM32H7 registers the SPI master and the GPIO helper
// touch. CR1, IER and IFCR of SPI, BSRR of GPIO, and LIFCR/HIFCR of DMA call
// into the test (test_stm32_spi_driver.cpp), which logs the order of
// chip-select, SPE and CSTART changes and clears the flags as hardware would.
#include <cstddef>
#include <cstdint>

#include "../stm32_irq_shim.hpp"

namespace spi_shim {
enum class Reg : uint8_t { SpiCr1, SpiIer, SpiIfcr, GpioBsrr, DmaLifcr, DmaHifcr };
/// Reads give the stored word.
inline uint32_t read(const void *reg, Reg) { return *static_cast<const uint32_t *>(reg); }
void write(void *reg, Reg which, uint32_t value); ///< the test defines it
} // namespace spi_shim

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

namespace spi_shim {
inline constexpr unsigned kPorts = 11;
extern GPIO_TypeDef gpio[kPorts];
extern RCC_TypeDef rcc;
} // namespace spi_shim

#define RCC (&spi_shim::rcc)
#define GPIOA_BASE (reinterpret_cast<uintptr_t>(&spi_shim::gpio[0]))
#define GPIOB_BASE (reinterpret_cast<uintptr_t>(&spi_shim::gpio[1]))
