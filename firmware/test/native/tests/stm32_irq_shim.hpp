#pragma once
// What the STM32 register models share: PRIMASK and the NVIC as state a test
// reads, and a register whose accesses call the model. Each model keeps its own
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
    unsigned masked_sections = 0; ///< __disable_irq() calls with the mask clear
};
inline State state; ///< a test's fixture sets it back to `State{}`
} // namespace irq_shim

/// A register that calls `onRead(this, kWhich)` before a read takes `value`, and
/// `onWrite(this, kWhich, written)` in place of a write, both from the namespace
/// of `kWhich`'s enum. A read gives a reference, because drivers read some
/// registers back through one.
template <auto kWhich>
struct HookedReg {
    uint32_t value = 0; ///< the stored word; the model reads and writes it directly
    operator const uint32_t &() const
    {
        onRead(this, kWhich);
        return value;
    }
    HookedReg &operator=(uint32_t v)
    {
        onWrite(this, kWhich, v);
        return *this;
    }
};

inline uint32_t __get_PRIMASK() { return irq_shim::state.primask; }
inline void __set_PRIMASK(uint32_t mask) { irq_shim::state.primask = mask; }
inline void __disable_irq()
{
    if (irq_shim::state.primask == 0U) { ++irq_shim::state.masked_sections; }
    irq_shim::state.primask = 1;
}

inline void NVIC_SetPriority(IRQn_Type irq, uint32_t priority) { irq_shim::state.priority[irq] = priority; }
inline void NVIC_ClearPendingIRQ(IRQn_Type irq) { ++irq_shim::state.pending_clears[irq]; }
inline void NVIC_EnableIRQ(IRQn_Type irq) { irq_shim::state.enabled[irq] = true; }
inline void NVIC_DisableIRQ(IRQn_Type irq) { irq_shim::state.enabled[irq] = false; }
