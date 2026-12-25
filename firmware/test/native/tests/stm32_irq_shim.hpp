#pragma once
// What the STM32H7 driver shims (stm32_i2c_shim, stm32_spi_shim,
// stm32_usart_shim) share: PRIMASK and the NVIC as state a test reads, and a
// register whose accesses call the test's model. Each shim keeps its own
// register layout.
#include <cstdint>

enum IRQn_Type : int {};

namespace irq_shim {
inline constexpr int kIrqs = 256;
struct State {
    uint32_t primask = 0;
    uint32_t priority[kIrqs] = {};
    bool enabled[kIrqs] = {};
    unsigned pending_clears[kIrqs] = {};
};
inline State state; ///< a test's fixture sets it back to `State{}`
} // namespace irq_shim

/// A register that calls `read(this, kWhich)` and `write(this, kWhich, value)`
/// from the namespace of `kWhich`'s enum.
template <auto kWhich>
struct HookedReg {
    uint32_t value = 0; ///< the stored word; the model reads and writes it directly
    operator uint32_t() const { return read(this, kWhich); }
    HookedReg &operator=(uint32_t v)
    {
        write(this, kWhich, v);
        return *this;
    }
};

inline uint32_t __get_PRIMASK() { return irq_shim::state.primask; }
inline void __set_PRIMASK(uint32_t mask) { irq_shim::state.primask = mask; }
inline void __disable_irq() { irq_shim::state.primask = 1; }

inline void NVIC_SetPriority(IRQn_Type irq, uint32_t priority) { irq_shim::state.priority[irq] = priority; }
inline void NVIC_ClearPendingIRQ(IRQn_Type irq) { ++irq_shim::state.pending_clears[irq]; }
inline void NVIC_EnableIRQ(IRQn_Type irq) { irq_shim::state.enabled[irq] = true; }
inline void NVIC_DisableIRQ(IRQn_Type irq) { irq_shim::state.enabled[irq] = false; }
