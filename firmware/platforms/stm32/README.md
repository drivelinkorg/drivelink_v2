# STM32 Platform (`firmware/platforms/stm32/`)

Shared bare-metal and FreeRTOS platform layer for DriveLink STM32 targets
(`stm32h723` main controller and later `aux-f411`, D-6).

## Layout

| Path | Purpose | Build |
|---|---|---|
| `cmake/arm-none-eabi.cmake` | Cross-compilation toolchain file (Arm GCC, `--specs=nano.specs`) | Arm targets |
| [`core_os/`](core_os/README.md) | FreeRTOS task hook, internal heap, TIM5 timers, KV and IWDG supervision | H723 application |
| [`nor/`](nor/README.md) and [`octospi/`](octospi/README.md) | W25Q64 commands, partition bounds and the H7 indirect transport | H723 application |
| [`flash/`](flash/README.md) | H7 internal flash erase, program, ECC-checked reads and CRC unit for the loader's update engine | H723 loader |
| `boot/` | Pure C++20 boot contract: versioned SRAM4 `HandoffBlock`, centralized `boot_policy`, app vector checks, the startup-guard reset after an update, `LedCode` patterns, checked `H723ClockPlan` | `native` & Arm targets |
| `cortex_m7/` | Cortex-M7 bare-metal helpers: table-driven 16-region MPU & I/D-cache setup, D2/AXI/SRAM4 section macros & ECC flush, fault trampolines, vector-table jump | Arm Cortex-M7 targets |
| [`usb/`](usb/README.md) | Pure C++20 USB connection lifecycle state machine (`UsbLifecycle`) | `native` & Arm targets |

## Constraints

- `boot/` and `usb/` are pure C++20 with zero CMSIS, LL/HAL, FreeRTOS, or OS headers, and are unit-tested in `firmware/test/native/`.
- All first-party targets compile with `-Wall -Wextra -Werror`.
- Third-party `vendor/` includes are added as `SYSTEM` headers and never patched.
- Never name any file or directory `aux` (Windows reserves the name).
