# STM32F411 aux target (WeAct Black Pill)

The F411 skeleton for the aux controller ([design](../../../plans/aux_controller/design.md);
Phase 9a): a FreeRTOS image on the [shared STM32 platform](../../../firmware/platforms/stm32/README.md)
for the WeAct Black Pill (STM32F411CEU6, 25 MHz crystal). It brings up the
clocks, the TIM5 microsecond clock and timer service, the IWDG and the shared
USB CDC, and runs one console task. It does not run the aux link yet: no
`Hal`, `LinkSlave` or bus slave. The `aux-f411` check builds it with zero
warnings; `aux-native` tests its pure parts. Build and flash commands:
[development guide](../../../docs/development.md); the bench board:
[bench](../../../docs/bench.md).

## Layout

| Path | What |
|---|---|
| `include/aux_f411/` | Pure headers, built natively too: `clock_plan.hpp` (the PLL, bus dividers, voltage scale and flash wait states, checked at compile time with the H723's shared checks in `stm32_boot/clock_plan_checks.hpp`), `dfu_serial.hpp` (the serial ROM DFU reports, from the UID) and `f411_board.hpp` (`F411Board`: the common `Board` plus the SPI and I2C pins) |
| `boards/` | `blackpill.hpp`: `blackpillSpi()` (SPI2 on PB12-PB15, node id 0) and `blackpillI2c()` (I2C2 on PB10/PB3, 0x30 plus straps PB0/PB1, D-14), both with the driver enable on PA10 and the limits the STM32 TIM driver serves; pure, tested in `aux-native` against the generated hwcaps boards |
| `src/` | `startup.s` (vector table and reset), `main.cpp`, `clocks.cpp` (applies the clock plan), `device_identity.cpp`, `faults.cpp` |
| `config/` | `stm32_device.h`, `FreeRTOSConfig.h` and `tusb_config.h` (each includes the platform's shared config in `firmware/platforms/stm32/config/`), `usb_identity.h` |
| `memory_map.json` | The app region (all 512 KB of flash from `0x08000000`), the 128 KB SRAM and the main stack; CMake checks it and generates `stm32f411_memory.ld` |
| `linker/` | `stm32f411_memory.ld.in` (the generated memory regions) and `app.ld` |
| `notices/` | The licence notices of the F4 vendor sources the image builds |

The build adds `protocol/`, `hwcaps/`, the platform's `boot/`, `usb/`, `gpio/`,
`iwdg/` and `core_os/` (`memory.cpp`, `syscalls.cpp`), the `link` and
`rtos_util` components, and the vendored F4 CMSIS, LL RCC, FreeRTOS and
tinyusb. It also builds, without linking them, the platform's `tim/` (with
`tim_units_f411.cpp`) and `module_adapters/`, so the F4 keeps compiling the
pin types' backends.

## Clocks and memory

The 25 MHz crystal (Y2 on the WeAct schematic) through the PLL: /25 = 1 MHz,
x192 = 192 MHz VCO, /2 = 96 MHz SYSCLK and HCLK, /4 = 48 MHz for USB; APB1
48 MHz (its timers 96 MHz), APB2 96 MHz; voltage scale 1 and 3 flash wait
states. `initClocks()` raises the wait states before switching to the PLL
and reads every step back with a bounded wait; if the crystal or the PLL
does not start, or RCC reports rates other than the plan's, the board falls
back to the HSI and blinks the LED fast, with no USB and no watchdog.

The image fills flash from `0x08000000`, where ROM DFU writes it.
`SystemInit` points `VTOR` there, since DFU's Go leaves it at the system
memory. The main stack sits at the bottom of SRAM (an overflow faults rather
than corrupting `.data`), then `.data`, `.bss` and the 48 KiB FreeRTOS heap,
which `malloc` and `free` use.

## Console

The board enumerates as a CDC device, `0x1209:0x000F` ("DriveLink WeAct
BlackPill STM32F411"; the H723 is `0x1209:0x0010`). Once per USB connection
(after each enumeration, not each time a terminal reopens the port) it sends
one identity line; tinyusb keeps it until a host reads it. Then it sends a
heartbeat line a second:

```
DriveLink aux F411 version=0.3.2+g1234567 build=0123456789abcdef uid=<24 hex digits> dfu_serial=<12 hex digits>
heartbeat up_ms=4000 heap_free=... stack_free console=... usb_cdc=... timer_service=... idle=...
```

`dfu_serial` is the serial ROM DFU reports for the same chip, which
`bench_fw.py f411` uses to pick the board. The PC13 LED (lit low) blinks
once a second (on and off for half a second each). Any fault, stack
overflow or failed allocation resets the MCU.

## Watchdog and bench mode

The console task feeds the IWDG every 250 ms, with a timeout of at least
1 s (1 s at the datasheet's fastest LSI). `DRIVELINK_F411_BENCH_STARTUP=hang`,
built only in `build/startup-hang` (the normal `build` refuses it), stops
feeding after three heartbeats so the bench sees the IWDG reset (B1).
`bench_fw.py f411` stamps and checks the mode next to the binary
(`drivelink_f411_app.bin.mode`).

## Rules

- Pins: only PC13 (the LED) and PA11/PA12 (USB). The KEY on PA0, BOOT1 on
  PB2 and everything else stay at reset until a later phase gives them a job.
- Its pure parts stay in `include/aux_f411/` so `aux-native` tests them.
- No family `#ifdef` in shared sources: what is F4-only lives here or in the
  platform's `family/f4/` files.
- The platform's real-time rules hold ([firmware/CLAUDE.md](../../../firmware/CLAUDE.md)).
