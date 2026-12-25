#pragma once
// A model of the STM32H7 registers the USART driver touches. ISR, ICR, RQR,
// RDR and TDR call into the test's line model (test_stm32_usart_driver.cpp)
// on every read and write, so the model can act as the peripheral: report
// FIFO levels, clear flags on ICR, take bytes from TDR, hand them out of RDR.
#include <cstddef>
#include <cstdint>

#include "../stm32_irq_shim.hpp"

namespace usart_shim {
enum class Reg : uint8_t { Isr, Icr, Rqr, Rdr, Tdr };
/// The test defines these; `reg` points at the register inside its USART_TypeDef.
uint32_t read(const void *reg, Reg which);
void write(void *reg, Reg which, uint32_t value);
} // namespace usart_shim

struct USART_TypeDef {
    uint32_t CR1 = 0;
    uint32_t CR2 = 0;
    uint32_t CR3 = 0;
    uint32_t BRR = 0;
    uint32_t GTPR = 0;
    uint32_t RTOR = 0;
    HookedReg<usart_shim::Reg::Rqr> RQR;
    HookedReg<usart_shim::Reg::Isr> ISR;
    HookedReg<usart_shim::Reg::Icr> ICR;
    HookedReg<usart_shim::Reg::Rdr> RDR;
    HookedReg<usart_shim::Reg::Tdr> TDR;
    uint32_t PRESC = 0;
};

struct RCC_TypeDef {
    uint32_t APB1LENR = 0;
    uint32_t APB2ENR = 0;
    uint32_t APB1LRSTR = 0;
    uint32_t APB2RSTR = 0;
};

namespace usart_shim {
extern RCC_TypeDef rcc;
} // namespace usart_shim

#define RCC (&usart_shim::rcc)
