# Shared Cortex-M helpers

The parts of a loader that are the same on a Cortex-M4 (the aux F411) and a
Cortex-M7 (the H723) (aux_controller/D-30). `drivelink_stm32_cm`, namespace
`stm32_cm`; the sources include the target's `stm32_device.h`. The F411
bootloader uses the jump; the H723's loader and app also use the trampolines.

| Header | What it does |
|---|---|
| [`vector_jump.hpp`](include/stm32_cm/vector_jump.hpp) | `clearNvic()`, `quietCore()` and `branchToVectorTable(base)` |
| [`fault_trampolines.hpp`](include/stm32_cm/fault_trampolines.hpp) | The fault vectors, and the `drivelinkStm32FaultHandler()` the image defines |

## Vector-table jump

1. `quietCore()` turns interrupts off, stops SysTick, clears every NVIC enable
   and pending bit, disables the configurable faults and clears their status.
   `clearNvic()` is its NVIC step alone, for the H723 loader's own shutdown when
   there is no app to start.
2. `branchToVectorTable(base)` sets VTOR, clears CONTROL and BASEPRI, loads MSP
   from the table, turns interrupts on and branches to the reset handler.

A Cortex-M7 image calls `stm32_cm7::jumpToVectorTable()`
([cortex_m7](../cortex_m7/README.md#vector-table-jump)), which turns the caches
and the MPU off between the two.

## Fault trampolines

- Naked HardFault, MemManage, BusFault, UsageFault, NMI and `Default_Handler`
  vectors pass `drivelinkStm32FaultHandler()` the stacked frame (MSP or PSP, by
  EXC_RETURN bit 2), the reason and EXC_RETURN. The reasons are the
  `CrashReason` values of [`boot/`](../boot/README.md); NMI and
  `Default_Handler` are the unexpected exception, 8.
- They override the startup file's weak vectors only when the library's object
  is linked. The code that defines `drivelinkStm32FaultHandler()` therefore
  calls `stm32_cm::linkFaultTrampolines()`; the H723's
  `configureFaultHandlers()` does.

## Tests

None natively; the `fw-h723` and `aux-f411` checks build it.
