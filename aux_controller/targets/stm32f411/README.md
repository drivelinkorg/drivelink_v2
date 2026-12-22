# STM32F411 aux target (WeAct Black Pill)

The F411 aux controller ([design](../../../plans/aux_controller/design.md);
Phases 9a, 9c and 9d): a FreeRTOS image on the [shared STM32 platform](../../../firmware/platforms/stm32/README.md)
for the WeAct Black Pill (STM32F411CEU6, 25 MHz crystal). It brings up the
clocks, the TIM5 microsecond clock and timer service, the IWDG and the shared
USB CDC, and runs the aux link over SPI2 or I2C2 on the shared
[runtime](../../runtime/README.md): `LinkSlave` with the seam `Hal` over the
platform's `module_adapters`, the [SPI v1 slave](../../../firmware/platforms/stm32/spi_v1_slave/README.md)
or the [I2C v1 target](../../../firmware/platforms/stm32/i2c_v1_slave/README.md),
the link and stats tasks, and the 9a console task. Each image runs one
board, chosen when it is built (aux_controller/D-20, [below](#the-images)). The
`aux-f411` check builds every image and both bootloaders with zero
warnings; `aux-native` tests its pure parts. Since 10a the app starts from
its own [bootloader](#the-bootloader) at `0x08000000`, which can install a
new app over the aux link (aux_controller/D-25 to aux_controller/D-30). Build and flash commands:
[development guide](../../../docs/development.md); the bench board:
[bench](../../../docs/bench.md).

## Layout

| Path | What |
|---|---|
| `include/aux_f411/` | Pure headers, built natively too: `clock_plan.hpp` (the PLL, bus dividers, voltage scale and flash wait states, checked at compile time with the H723's shared checks in `stm32_boot/clock_plan_checks.hpp`), `dfu_serial.hpp` (the serial ROM DFU reports, from the UID), `session_seed.hpp` (the session id's noise mix, aux_controller/D-13) and `f411_board.hpp` (`F411Board`: the common `Board` plus the SPI and I2C pins) |
| `boards/` | `blackpill.hpp`: `blackpillSpi()` (SPI2 on PB12-PB15, node id 0), `blackpillI2c(clock_hz)` (I2C2 on PB10/PB3, 0x30 plus straps PB0/PB1, aux_controller/D-14) and `boardFor()` (the image's board, aux_controller/D-20), all with the driver enable on PA10 and the limits the STM32 TIM driver serves; pure, tested in `aux-native` against the generated hwcaps boards |
| `src/` | `startup.s` (vector table and reset), `main.cpp` (the wiring, identity and console; `F411BootloaderEntry` and the handoff on the boot line), `app_descriptor.cpp` (the app descriptor the bootloader and DriveLink check, aux_controller/D-30), `shared_region.cpp` (the shared block at the top of SRAM and the session id kept in it), `board_pins.cpp` (the pins both images set at boot, the LED and the clock-failure loop), `runtime_transport.hpp` (the runtime's `Transport` over the RTOS-free SPI and I2C transports), `clocks.cpp` (applies the clock plan), `device_identity.cpp`, `faults.cpp`, `f411_board_io.cpp` (`F411BoardIo`: the driver enable, straps, pin release and refused-open line), `spi_transport.cpp` (the runtime's `Transport` over the SPI v1 slave, and SPI2's vectors), `i2c_transport.cpp` (the same over the I2C v1 target, and I2C2's vectors), `transport_glue.hpp` (what the two share: the driver a vector serves, the reply load, the counters' names and the `LinkHooks` each image wakes), `session_noise.cpp` (the ADC noise for the session id); the bootloader's own: `boot_startup.s` (copies the image to SRAM and runs it there), `boot_main.cpp` (the boot decision, the window, the update loop and the launch) and `boot_no_channels.cpp` (link-time stand-ins for the channel code the bootloader never runs, so it fits its 32 KB) |
| `config/` | `stm32_device.h`, `FreeRTOSConfig.h` and `tusb_config.h` (each includes the platform's shared config in `firmware/platforms/stm32/config/`), `usb_identity.h` |
| `memory_map.json` | The bootloader, record and app regions (aux_controller/D-25, [below](#the-bootloader)), the SRAM with the 64-byte shared block at its top, and each image's main stack; CMake checks it and generates `stm32f411_memory.ld` |
| `linker/` | `stm32f411_memory.ld.in` (the generated memory regions), `app.ld` (the app at `0x0800C000`, its descriptor in the first 4 KB) and `boot.ld` (the bootloader: stored in its 32 KB, run from SRAM) |
| `notices/` | The licence notices of the F4 vendor sources the image builds |

The build adds `protocol/`, `hwcaps/`, `aux_controller/common/`,
`aux_controller/bootloader/` and `runtime/` (with its STM32 adapters), the platform's `boot/`, `usb/`,
`gpio/`, `iwdg/`, `tim/` (with `tim_units_f411.cpp`), `module_adapters/`,
`slave_buffers/`, `flash/` and `cortex_m/` (the bootloader), the
`fw_update` component, the image's link driver (`spi_v1_slave/` or `i2c_v1_slave/`, each with
its `units_f411.cpp`) and `core_os/` (`memory.cpp`,
`syscalls.cpp`), the `link` and `rtos_util` components, and the vendored F4
CMSIS, LL RCC, FreeRTOS and tinyusb. Since 9c the image links `tim/` and
`module_adapters/`: the channels run on them.

## Clocks and memory

The 25 MHz crystal (Y2 on the WeAct schematic) through the PLL: /25 = 1 MHz,
x192 = 192 MHz VCO, /2 = 96 MHz SYSCLK and HCLK, /4 = 48 MHz for USB; APB1
48 MHz (its timers 96 MHz), APB2 96 MHz; voltage scale 1 and 3 flash wait
states. `initClocks()` raises the wait states before switching to the PLL
and reads every step back with a bounded wait; if the crystal or the PLL
does not start, or RCC reports rates other than the plan's, the board falls
back to the HSI and blinks the LED fast, with no USB and no watchdog.

The app runs from `0x0800C000` (sector 3, aux_controller/D-25); its `SystemInit` points
`VTOR` there (`VECT_TAB_OFFSET`). The main stack sits at the bottom of SRAM
(an overflow faults rather than corrupting `.data`), then `.data`, `.bss`
and the 48 KiB FreeRTOS heap, which `malloc` and `free` use. The top 64
bytes of SRAM are the shared block, which neither image initializes: the
bootloader's request word and handoff, and the last session id (aux_controller/D-13).

## Console

The board enumerates as a CDC device, `0x1209:0x000F` ("DriveLink WeAct
BlackPill STM32F411"; the H723 is `0x1209:0x0010`). On each USB connection and whenever a host opens the port (DTR rising) it
sends the identity line and the boot line (an I2C image adds `i2c_hz=`,
the clock its exchange starts assume, aux_controller/D-20), then any start-up error the link
had; tinyusb keeps them until a host reads them. Then a heartbeat line a
second, and the runtime's three stats lines every 5 s
([stats.hpp](../../runtime/include/drivelink/aux_runtime/stats.hpp)):

```
DriveLink aux F411 version=0.3.2+g1234567 build=0123456789abcdef uid=<24 hex digits> dfu_serial=<12 hex digits>
aux boot board=blackpill-spi transport=spi node_id=0x00 straps=0x0 session=0x1a2b version=0.3.2 build_id=01234567 link=started
heartbeat up_ms=4000 heap_free=... stack_free console=... usb_cdc=... timer_service=... idle=...
aux link: cyc_good=... crc=... header=... ... wakes=... max_service_us=...
aux control: ticks=... missed=... max_lateness_us=... timer_errors=...
aux driver: transfers=... nss_falls=... not_armed=... rx_overrun=... dma_err=... spi_err=... no_edge=... reply_busy=... hal_write_err=... hal_open_fail=... stack_free link=... stats=...
```

On an I2C image the boot and driver lines read:

```
aux boot board=blackpill-i2c transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000 session=0x1a2b version=0.3.2 build_id=01234567 link=started
aux driver: requests=... partial=... rx_overflow=... rx_overrun=... bus_release=... berr=... arlo=... ovr=... resets=... start_fallback=... reply_busy=... hal_write_err=... hal_open_fail=... stack_free link=... stats=...
```

Since 10a the boot line ends with the bootloader's handoff:

```
... link=started boot_csr=0x0e000000 window=0 requested=0 installed=0 sha_us=41230 image_bytes=76336 bootloader=0.3.2
```

`boot_csr` is RCC_CSR as the bootloader read it at the reset that led here
(the bootloader clears the flags), `window` says the 200 ms window was
open, `requested` that the app had asked to stay in the bootloader,
`installed` that this boot follows an update, `sha_us` the image check's
time and `bootloader` the bootloader's version. Without a valid handoff
the line ends `bootloader=none`.

`link=` is `started`, `board_check_failed` (the board file failed
`checkBoard()`; no link) or `runner_failed`. A start-up error prints as
`aux error: <what>: err=<n>`, a refused channel open at START as
`aux hal: motor 0 (PWM 0x06, DIR 0x05, 25000 Hz) refused: err=-16`. The
console task and the stats task write whole lines under one lock, so their
lines never interleave; a line that finds the port closed or its buffer
full is dropped.

`dfu_serial` is the serial ROM DFU reports for the same chip, which
`bench_fw.py f411` uses to pick the board. The PC13 LED (lit low) blinks
once a second (on and off for half a second each). Any fault, stack
overflow or failed allocation resets the MCU.

## The aux link

- **Pins.** The SPI image: SPI2 on PB12 (NSS), PB13 (SCK), PB14 (MISO),
  PB15 (MOSI), AF5, mode 0, node id 0. The I2C images: I2C2 on PB10 (SCL,
  AF4) and PB3 (SDA, AF9), open-drain with no pull (the bus has its
  pull-ups), at 0x30 plus the straps PB0 (+1) and PB1 (+2), read once at
  boot with their pull-downs and then left analog (aux_controller/D-14; a jumper to 3V3
  sets one, with the power off). Each image
  keeps the other's pins reserved. Both: the driver enable on PA10 (high
  enables, driven low at boot; the motor driver board needs a pull-down on
  it, design §6.2). Channels take the module pins of
  [the board table](../../../docs/boards/weact_blackpill_f411_aux_spi.md)
  on the timers CONFIGURE resolved; TIM5 is the system clock.
- **Identity (HELLO).** The repo version, the first four bytes of the ELF
  build id, `McuKind::Stm32f411`, the 12-byte UID and a session id that
  changes every boot (aux_controller/D-13: ADC noise of the temperature sensor and
  VREFINT, the clock start-up's cycle count, the TIM5 count at USB start
  and the UID, hashed, with the last boot's id from `.noinit`). The frame
  limits are the link's own ceilings.
- **Tasks.** The link task (`aux_link`): 6 KiB stack, priority 25 (below
  USB and the timer service), a 1 kHz poll. The stats task (`aux_stats`):
  4 KiB, priority 2, every 5 s. The console task: 4 KiB, priority 2.
- **Watchdog.** The link task feeds the IWDG from its start; until then, or
  when the link does not start, the console task does. So a hung link task
  resets the board within about a second (1 s at the fastest LSI, up to
  about 2.8 s at the slowest), and every output returns to its reset state.

## The images

`DRIVELINK_F411_LINK` (a CMake cache value) picks the board (aux_controller/D-20): `spi`
(the default, in `build/`), `i2c` (400 kHz, in `build/i2c/`) or
`i2c_100khz` (100 kHz, in `build/i2c-100khz/`). The presets `f411`,
`f411-i2c` and `f411-i2c-100khz` set it; `bench_fw.py f411 --image` builds
and flashes one. The normal `build/` refuses an I2C link, and the hang
image (below) is SPI only. The stamp beside the binary names the link, so
`bench_fw.py` refuses to flash an image other than the one asked for.

On I2C (design §5.7, aux_controller/D-18, aux_controller/D-19):

- **The exchange start.** The transport takes the time of the request's
  first byte and of the read-address match and hands
  `aux_common::i2cExchangeStart()` the image's clock, as the S3 aux does. A
  start it cannot place falls back to the match and counts
  `start_fallback`. So DriveLink's `bus.i2c` must run at the image's clock:
  `i2c_hz=` in the boot line says which.
- **Every transfer ends in a reset.** The target resets I2C2 through SWRST
  at the end of every transfer addressed to it (the NACK of the read's last
  byte, a STOP, or a bus error), so the next read starts at the newest
  reply's first byte whatever the last one did. `resets` grows by one per
  exchange.
- **Stuck bus.** The link task's every wake (1 kHz) checks the bus: BUSY
  with no byte moving, or SCL low, for 20 ms resets the unit and lets go of
  SDA (`bus_release`).
- **Clock stretching** only from the read-address match until the reply's
  first byte is in DR; a read longer than the reply gets zeros.
- **Counters.** `requests` (requests handed to the link), `partial` (reads
  that took fewer bytes than the reply), `rx_overflow`, `rx_overrun`,
  `bus_release`, `berr`, `arlo`, `ovr`, `resets`, then the transport's
  `start_fallback` and `reply_busy` (a reply that found both TX buffers
  busy). On a clean bus only `requests` and `resets` grow; the bench's
  `steady` on I2C fails if `partial`, `rx_overflow`, `rx_overrun`,
  `bus_release`, `berr`, `arlo`, `ovr` or `start_fallback` grow.
- **Flashing on the bus.** The ROM bootloader is also an I2C2 target on
  PB10/PB3, at 0x39 (AN2606); the straps never reach it. Flash with the
  main's aux buses idle ([bench](../../../docs/bench.md#stm32f411-aux-black-pill)).

## The bootloader

Two bare-metal bootloader images, one per bus (aux_controller/D-29):
`drivelink_f411_boot_spi` (built in the SPI folders) and
`drivelink_f411_boot_i2c` (the I2C ones; it serves 100 and 400 kHz). Each
must fit sectors 0–1; today they take about 30,070 and 30,320 bytes of its
32,768.

| Region | Sectors | Address | Size |
|---|---|---|---|
| Bootloader | 0–1 | `0x08000000` | 32 KB |
| Record | 2 | `0x08008000` | 16 KB |
| App | 3–7 | `0x0800C000` | 464 KB |

- **Start.** `boot_startup.s` copies the image into SRAM and runs it there,
  so flash erases stall nothing it runs. Every boot takes the request in
  the shared block, reads and clears RCC_CSR (aux_controller/D-31) and
  quiets the core, since ROM DFU's Go gets here without a reset. A `Launch`
  request then starts the app at once. Otherwise it starts the 96 MHz
  clocks and TIM5, and checks the record, the app's SHA-256 and its vector
  table ([bootloader README](../../bootloader/README.md)). It
  holds on no record, an interrupted update or a bad image; a pin reset
  alone holds for the 200 ms window first (aux_controller/D-26), and ENTER_BOOTLOADER
  (the app's `F411BootloaderEntry`) holds until BOOT_APP.
- **Launch.** Every app start goes through a software reset with a
  `Launch` request and the handoff written, so the app starts from a reset
  state.
- **While it holds** it serves the aux link from a polling loop on its
  image's bus: HELLO reports `program = 1` and no channels, the update
  requests install a new app (aux_controller/D-27), and DriveLink's `link.aux` reports
  `AuxInBootloader` with a `BootloaderHold` record giving the reason
  (aux_controller/D-32). It reloads the IWDG and blinks the LED once a second, as the app does, but enumerates no USB port: a held board shows no CDC port.
- **The record** is written only after the image's SHA-256, descriptor and
  vector table check out. `bench_fw.py f411` writes one for the app it
  flashes over ROM
  DFU ([bench](../../../docs/bench.md#stm32f411-aux-black-pill)).

## Watchdog and bench mode

The IWDG times out after at least 1 s (1 s at the datasheet's fastest
LSI). The link task feeds it on every wake once it runs; before that the
console task feeds it every 250 ms. `DRIVELINK_F411_BENCH_STARTUP=hang`,
built only in `build/startup-hang` (the normal `build` refuses it), starts
no link and stops feeding after three heartbeats so the bench sees the
IWDG reset (9a's B1).
`bench_fw.py f411` stamps and checks the mode next to the binary
(`drivelink_f411_app.bin.mode`).

## Rules

- Outputs stay off until DriveLink commands them: every channel pin is at
  reset until START opens it, opens are forced low, and the driver enable
  stays low until a channel needs it (the [common README](../../common/README.md)'s
  safety rules; ask before changing one).
- A closed channel's pins go back to analog, the STM32 reset state (aux_controller/D-11).
- No allocation, logging or blocking per exchange or in an interrupt; the
  `Hal`'s channel opens and closes at START are the exception, as on the S3.
- Pins at boot: PC13 (the LED), PA11/PA12 (USB), PA10 (the driver enable,
  low), and the link's pins: SPI2's four, or on I2C PB10/PB3 (with the unit
  off, its address not acknowledged, until the link commits its first
  reply) and the straps PB0/PB1 (read once with their pull-downs, then
  back to analog). The KEY on PA0, BOOT1 on PB2 and every
  channel pin stay at reset.
- Its pure parts stay in `include/aux_f411/` so `aux-native` tests them;
  the bootloader's in `aux_controller/bootloader/`.
- The bootloader stays inside its 32 KB, with no RTOS, USB or allocation
  (aux_controller/D-29); the build fails when it does not fit.
- No family `#ifdef` in shared sources: what is F4-only lives here or in the
  platform's `family/f4/` files.
- The platform's real-time rules hold ([firmware/CLAUDE.md](../../../firmware/CLAUDE.md)).
