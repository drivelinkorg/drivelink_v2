#pragma once
// A model of the STM32H7 registers the USART driver touches. ISR, ICR, RQR,
// RDR and TDR call into the test's line model (test_stm32_usart_driver.cpp)
// on every read and write, so the model can act as the peripheral: report
// FIFO levels, clear flags on ICR, take bytes from TDR, hand them out of RDR.
#include <cstddef>
#include <cstdint>

namespace usart_shim {
enum class Reg : uint8_t { Isr, Icr, Rqr, Rdr, Tdr };
/// The test defines these; `reg` points at the register inside its USART_TypeDef.
uint32_t read(const void *reg, Reg which);
void write(void *reg, Reg which, uint32_t value);
} // namespace usart_shim

template <usart_shim::Reg kWhich>
struct HookedReg {
    uint32_t value = 0;
    operator uint32_t() const { return usart_shim::read(this, kWhich); }
    HookedReg &operator=(uint32_t v)
    {
        usart_shim::write(this, kWhich, v);
        return *this;
    }
};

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

enum IRQn_Type : int {};

namespace usart_shim {
inline constexpr int kIrqs = 256;
extern RCC_TypeDef rcc;
extern uint32_t primask;
extern unsigned primask_disables;
extern uint32_t nvic_priority[kIrqs];
extern bool nvic_enabled[kIrqs];
extern unsigned nvic_pending_clears[kIrqs];
} // namespace usart_shim

#define RCC (&usart_shim::rcc)

inline uint32_t __get_PRIMASK() { return usart_shim::primask; }
inline void __set_PRIMASK(uint32_t mask) { usart_shim::primask = mask; }
inline void __disable_irq()
{
    usart_shim::primask = 1;
    ++usart_shim::primask_disables;
}

inline void NVIC_SetPriority(IRQn_Type irq, uint32_t priority) { usart_shim::nvic_priority[irq] = priority; }
inline void NVIC_ClearPendingIRQ(IRQn_Type irq) { ++usart_shim::nvic_pending_clears[irq]; }
inline void NVIC_EnableIRQ(IRQn_Type irq) { usart_shim::nvic_enabled[irq] = true; }
inline void NVIC_DisableIRQ(IRQn_Type irq) { usart_shim::nvic_enabled[irq] = false; }
