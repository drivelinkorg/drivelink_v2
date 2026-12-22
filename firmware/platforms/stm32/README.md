# STM32 Platform (`firmware/platforms/stm32/`)

Shared bare-metal and FreeRTOS platform layer for DriveLink STM32 targets
(the `stm32h723` main controller and the `stm32f411` aux controller in
`aux_controller/targets/stm32f411/`, multi_controller/D-6).

## Layout

| Path | Purpose | Build |
|---|---|---|
| `cmake/arm-none-eabi.cmake` | Cross-compilation toolchain file (Arm GCC, `--specs=nano.specs`) | Arm targets |
| `cmake/drivelink_stm32.cmake` | Shared target build pieces: per-family CPU options, the CMSIS/LL interface library, the FreeRTOS kernel (ARM_CM4F, heap_4), `drivelink_rtos_util`, the tinyusb CDC device library (dwc2) and ELF finalize (`.bin`, `.hex`, `.map`, size) | Arm targets |
| `cmake/stamp_bench_image.cmake` | Writes `<image>.mode` (the bench startup mode and the image's SHA-256) after a target links, for `tools/bench_fw.py` | Arm targets |
| `config/` | Configuration shared by the targets: `drivelink_freertos_config.h` and `drivelink_tusb_config.h` (each target's `FreeRTOSConfig.h` and `tusb_config.h` set their own heap, MCU and buffer placement and include them) and `stm32_assert.h` (the LL drivers' assert hook); on every target's include path through the CMSIS library | Arm targets |
| [`core_os/`](core_os/README.md) | FreeRTOS task hook, internal heap, TIM5 timers, KV and IWDG supervision, newlib stubs | H723 application; the TIM5 clock, timer service, heap and stubs also the F411 |
| [`nor/`](nor/README.md) and [`octospi/`](octospi/README.md) | W25Q64 commands, partition bounds and the H7 indirect transport | H723 application |
| [`flash/`](flash/README.md) | Internal flash for the loaders: the H7's erase, program, ECC-checked reads and CRC unit (the H723 loader's update engine); the F4's variable-sector geometry and polled sector erase (the aux F411 bootloader) | H723 loader, F411 aux bootloader; the geometry headers `native` |
| `boot/` | Pure C++20 boot contract: versioned SRAM4 `HandoffBlock`, centralized `boot_policy`, app vector checks, the startup-guard reset after an update, `LedCode` patterns, checked `H723ClockPlan` and the divider and timer-clock checks it shares with the F411's plan (`clock_plan_checks.hpp`) | `native` & Arm targets |
| [`cortex_m/`](cortex_m/README.md) | Core-neutral Cortex-M helpers: the vector-table jump (`quietCore`, `branchToVectorTable`) and the fault trampolines | H723 loader and app (through `cortex_m7/`), F411 aux bootloader |
| `cortex_m7/` | Cortex-M7 bare-metal helpers: table-driven 16-region MPU & I/D-cache setup, D2/AXI/SRAM4 section macros & ECC flush, the H723's fault record, the vector-table jump with its caches and MPU off (over `cortex_m/`) | Arm Cortex-M7 targets |
| [`usb/`](usb/README.md) | Pure C++20 USB connection lifecycle state machine (`UsbLifecycle`), and `UsbCdc`, the tinyusb CDC transport over it with a per-family file | `UsbLifecycle`: `native` & Arm targets; `UsbCdc`: Arm targets |
| [`gpio/`](gpio/README.md) | Pin setup (alternate function, output, analog release) and BSRR writes by `hwcaps` pin code; per-family port clock | `native`, H723 application & F411 |
| [`tim/`](tim/README.md) | TIM v2 PWM channels (shared timers, interrupt-masked OCxM force) and encoder counters, with per-line unit tables (H72x, F411); pure `tim_math` | `native`, H723 application & F411 aux |
| [`iwdg/`](iwdg/README.md) | Independent watchdog start and feed over the family's instance; pure `iwdg_math` timeout setting | `native`, H723 application & F411 |
| [`i2c_v2/`](i2c_v2/README.md) | I2C v2 interrupt-driven master (RELOAD chunks, NACK/ARLO/timeout handling, BERR counted); pure `i2cTiming()` | `native` & H723 application |
| [`spi_h7/`](spi_h7/README.md) | H7 SPI DMA master: GPIO chip selects, a four-slot queue completed on EOT, `.dma_bss` buffers; pure `spiDivider()` | `native` & H723 application |
| [`spi_v1_slave/`](spi_v1_slave/README.md) | v1 SPI (F4) DMA slave with hardware NSS, reset and re-armed at every rising NSS edge, double-buffered | `native` & F411 aux |
| [`i2c_v1_slave/`](i2c_v1_slave/README.md) | v1 I2C (F4) interrupt-driven target: stretching only at the read-address match, reset through SWRST after every own transfer, a 20 ms stuck-bus release from the task, double-buffered | `native` & F411 aux |
| [`slave_buffers/`](slave_buffers/README.md) | Pure buffer ownership the SPI and I2C slaves share (two TX, two RX) and `fillTx()` | `native` & F411 aux |
| [`usart/`](usart/README.md) | USART/UART byte driver with FIFOs and interrupts (no DMA), SPSC rings; pure `usartBaud()`; the H723's UART host link | `native` & H723 application |
| [`module_adapters/`](module_adapters/README.md) | The `actuator.pwm_dir`, `feedback.quadrature` and `actuator.servo_pwm` backends over `tim/` and `gpio/`, and `link.aux`'s reset line | H723 application & F411 aux (its channels) |
| [`bus_master/`](bus_master/README.md) | `bus_master` (`I2cMaster`, `SpiMaster`, `Boot0`) over `i2c_v2/`, `spi_h7/` and `gpio/`, with SPI buffers from a `.dma_bss` pool | H723 application |

## Families

The shared sources name no MCU family. Each target's `config/` provides
`stm32_device.h`, which includes the family's CMSIS device header and the LL
headers the platform uses (`stm32h7xx.h` for the H723, `stm32f4xx.h` for the
F411); the shared sources include it, never a family header. What differs
between families sits in small per-family files the target selects by
setting `DRIVELINK_STM32_FAMILY` (`h7` or `f4`) before adding the
directories: `gpio/src/family/<family>/` (the port clock register),
`iwdg/src/family/<family>/` (the IWDG instance),
`core_os/src/family/<family>/` (the DWT unlock and TIM5's clock enable) and
`usb/src/family/<family>/` (the OTG core, its power, clock, reset and IRQ).
Per-line tables are named by their own variable (`DRIVELINK_STM32_TIM_UNITS`).
No shared source has a family `#ifdef`.

A target includes `cmake/drivelink_stm32.cmake` after `project()`, sets
`DRIVELINK_STM32_FAMILY`, and builds its CMSIS, FreeRTOS, `drivelink_rtos_util`
and tinyusb libraries and finalizes its ELFs with the module's functions; its
memory map, linker scripts, executables and bench modes stay its own.

## Constraints

- `boot/`, `usb/`'s `UsbLifecycle`, `tim/`'s `tim_math`, `i2c_v2/`'s `timing`, `spi_h7/`'s `spi_math`, `slave_buffers/` and `usart/`'s `usart_math` are pure C++20 with zero CMSIS, LL/HAL, FreeRTOS, or OS headers, and are unit-tested in `firmware/test/native/`. The TIM driver, the I2C and SPI masters, the SPI slave, the I2C target, the USART driver and the GPIO helper are tested there on register models.
- All first-party targets compile with `-Wall -Wextra -Werror`.
- Third-party `vendor/` includes are added as `SYSTEM` headers and never patched.
- Never name any file or directory `aux` (Windows reserves the name).
