# STM32 platform

The STM32 layer below the shared firmware components: boot contract,
peripheral drivers, `core_os` backend and module backends. Two targets build
it (multi_controller/D-6): the
[STM32H723 main controller](../../targets/stm32h723/README.md) and the
[STM32F411 aux controller](../../../aux_controller/targets/stm32f411/README.md).
The ESP-IDF counterpart is [platforms/esp_idf](../esp_idf/README.md).

## Layout

System layer:

| Folder | Owns | Built by |
|---|---|---|
| [`boot/`](boot/README.md) | The loader-app contract: handoff record, startup guard, vector and clock checks, LED codes | H723, F411, native |
| [`cortex_m/`](cortex_m/README.md) | Vector-table jump and fault trampolines for any Cortex-M | H723 (through `cortex_m7/`); the jump also the F411 bootloader |
| [`cortex_m7/`](cortex_m7/README.md) | MPU and caches, fault record, retained SRAM4 | H723 |
| [`core_os/`](core_os/README.md) | Tasks, TIM5 clock and timers, heap, KV, OTA, watchdog supervision, newlib stubs | H723 app; the clock, timers, heap and stubs also the F411 |
| [`flash/`](flash/README.md) | Internal flash erase and program: H7 and F4 | H723 loader, F411 bootloader; geometry native |
| [`nor/`](nor/README.md) | W25Q64 commands and partition bounds | H723 loader and app, native |
| [`octospi/`](octospi/README.md) | The H7 transport under `nor/` | H723 loader and app |
| [`iwdg/`](iwdg/README.md) | Independent watchdog start and feed | H723 app, F411; the math native |

Drivers and the backends over them:

| Folder | Owns | Built by |
|---|---|---|
| [`gpio/`](gpio/README.md) | Pin setup and writes by `hwcaps` pin code | H723 app, F411, native |
| [`tim/`](tim/README.md) | PWM channels and encoder counters, with per-line unit tables | H723 app, F411, native |
| [`i2c_v2/`](i2c_v2/README.md) | Interrupt-driven I2C v2 master | H723 app, native |
| [`spi_h7/`](spi_h7/README.md) | SPI DMA master | H723 app, native |
| [`usart/`](usart/README.md) | USART byte driver, the H723's UART host link | H723 app, native |
| [`usb/`](usb/README.md) | USB connection lifecycle and the tinyusb CDC transport | H723 app, F411; the lifecycle native |
| [`spi_v1_slave/`](spi_v1_slave/README.md) | SPI v1 DMA slave | F411, native |
| [`i2c_v1_slave/`](i2c_v1_slave/README.md) | I2C v1 interrupt-driven target | F411, native |
| [`slave_buffers/`](slave_buffers/README.md) | Buffer ownership of the two slaves | F411, native |
| [`module_adapters/`](module_adapters/README.md) | Motor, encoder and servo backends, `link.aux`'s reset line | H723 app; its channels also the F411 |
| [`bus_master/`](bus_master/README.md) | `I2cMaster`, `SpiMaster` and `Boot0` | H723 app |

Build files, without a README of their own:

| File | Purpose |
|---|---|
| [`cmake/arm-none-eabi.cmake`](cmake/arm-none-eabi.cmake) | Toolchain file: Arm GCC with `nano.specs` |
| [`cmake/drivelink_stm32.cmake`](cmake/drivelink_stm32.cmake) | Shared build functions: CPU options per family, the CMSIS and LL library, the FreeRTOS kernel (ARM_CM4F port, heap_4), `drivelink_rtos_util`, `drivelink_os_base`, the tinyusb CDC library (dwc2), and ELF finalize (`.bin`, `.hex`, `.map`, size) |
| [`cmake/stamp_bench_image.cmake`](cmake/stamp_bench_image.cmake) | Writes `<image>.mode` after the link: the bench startup mode and the image's SHA-256, for `tools/bench_fw.py` |
| [`config/`](config/) | `drivelink_freertos_config.h` and `drivelink_tusb_config.h`, which a target's own `FreeRTOSConfig.h` and `tusb_config.h` include after setting their heap, MCU and buffer placement, and `stm32_assert.h`, the LL drivers' assert hook. The CMSIS library puts the folder on every target's include path |

## Families

A source that both families build has no family `#ifdef` and includes no family
header.

- **Device header.** Each target's `config/` provides `stm32_device.h`, which
  includes the family's CMSIS device header and the LL headers the platform
  uses (`stm32h7xx.h` or `stm32f4xx.h`). The shared sources include that.
- **Family files.** A target sets `DRIVELINK_STM32_FAMILY` (`h7` or `f4`)
  before it adds the directories. It selects one small file per difference:

  | Folder | Holds |
  |---|---|
  | `gpio/src/family/<family>/` | The port clock register |
  | `iwdg/src/family/<family>/` | The IWDG instance |
  | `core_os/src/family/<family>/` | The DWT unlock and TIM5's clock enable |
  | `usb/src/family/<family>/` | The OTG core, its power, clock, reset and IRQ |

- **Per-line tables** have a variable of their own:
  `DRIVELINK_STM32_TIM_UNITS`.
- The H7-only sources (`cortex_m7/`, the H7 half of `flash/`, `octospi/`,
  `i2c_v2/`, `spi_h7/`, `usart/`) include `stm32h7xx.h` directly.

A target includes `cmake/drivelink_stm32.cmake` after `project()`, sets
`DRIVELINK_STM32_FAMILY`, builds its CMSIS, FreeRTOS, `drivelink_rtos_util`,
`drivelink_os_base` and tinyusb libraries with the module's functions, and finalizes its ELFs with
them. Its memory map, linker scripts, executables and bench modes stay its own.

## Constraints

- These are pure C++20, with no CMSIS, LL, HAL, FreeRTOS or OS header:
  `boot/`, `slave_buffers/`, `usb/`'s `UsbLifecycle`, `tim/`'s `tim_math`,
  `i2c_v2/`'s `timing`, `spi_h7/`'s `spi_math`, `usart/`'s `usart_math`,
  `iwdg/`'s `iwdg_math` and `flash/`'s geometry headers.
- First-party targets call
  [`drivelink_warnings()`](../../../docs/development.md#compiler-warnings-cmakedrivelinkwarningscmake).
- `vendor/` includes are added as `SYSTEM` and never patched.
- Never name a file or directory `aux`: Windows reserves the name.

## Tests

The pure headers are unit-tested in `firmware/test/native/`. The TIM, I2C, SPI,
USART, SPI slave, I2C target and GPIO drivers run there on register models. The
`fw-h723` and `aux-f411` checks build the rest.
