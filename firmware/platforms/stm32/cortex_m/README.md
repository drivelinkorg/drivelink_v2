# Shared Cortex-M helpers

The parts of a bare-metal loader that are the same on a Cortex-M4 (the aux
F411) and a Cortex-M7 (the H723), moved out of `cortex_m7/` in aux
controller Phase 10a (aux_controller/D-30). They include the target's `stm32_device.h`.

| Header | What it does |
|---|---|
| `stm32_cm/vector_jump.hpp` | `quietCore()`: interrupts off, SysTick stopped, every NVIC enable and pending bit cleared, the configurable faults disabled and their status cleared. `branchToVectorTable(base)`: VTOR, CONTROL and BASEPRI cleared, MSP from the table, interrupts on, a branch to its reset handler |
| `stm32_cm/fault_trampolines.hpp` | The naked HardFault, MemManage, BusFault, UsageFault, NMI and `Default_Handler` vectors: each passes the stacked frame (MSP or PSP by EXC_RETURN bit 2), its reason and EXC_RETURN to `drivelinkStm32FaultHandler()`, which the image defines |

- A Cortex-M7 image calls `stm32_cm7::jumpToVectorTable()`, which turns its
  caches and MPU off between the two calls.
- The trampolines override the startup file's weak vectors only when the
  library's object is linked: the code that defines
  `drivelinkStm32FaultHandler()` calls `stm32_cm::linkFaultTrampolines()`
  (the H723's `configureFaultHandlers()` does).
