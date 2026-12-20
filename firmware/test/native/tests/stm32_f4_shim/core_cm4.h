#pragma once
// A host stand-in for CMSIS core_cm4.h, so ST's real stm32f411xe.h (its
// peripheral structs, bases and bit names) compiles on the host: the
// qualifiers the device header uses, and PRIMASK recorded like the H7 shim's.
#include <cstdint>

#define __I volatile const
#define __O volatile
#define __IO volatile
#define __IM volatile const
#define __OM volatile
#define __IOM volatile

namespace f4_shim {
extern uint32_t primask;
void disableIrq(); ///< the test's: sets primask and counts masked sections
// The NVIC calls, recorded by a test that makes them (the SPI slave's).
void nvicSetPriority(int irq, uint32_t priority);
void nvicEnable(int irq);
void nvicClearPending(int irq);
} // namespace f4_shim

inline uint32_t __get_PRIMASK() { return f4_shim::primask; }
inline void __set_PRIMASK(uint32_t mask) { f4_shim::primask = mask; }
inline void __disable_irq() { f4_shim::disableIrq(); }

// Defined only where used: a test that calls them defines the recorders.
#define NVIC_SetPriority(irq, priority) f4_shim::nvicSetPriority(static_cast<int>(irq), (priority))
#define NVIC_EnableIRQ(irq) f4_shim::nvicEnable(static_cast<int>(irq))
#define NVIC_ClearPendingIRQ(irq) f4_shim::nvicClearPending(static_cast<int>(irq))
