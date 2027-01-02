# STM32F411 aux target (WeAct Black Pill)

The aux controller firmware for the WeAct Black Pill (STM32F411CEU6, 25 MHz
crystal): a FreeRTOS image on the
[shared STM32 platform](../../../firmware/platforms/stm32/README.md).

- It brings up the clocks, the TIM5 microsecond clock and timer service, the IWDG
  and the shared USB CDC, and runs the aux link over SPI2 or I2C2 on the shared
  [runtime](../../runtime/README.md): `LinkSlave` with the seam `Hal` over the
  platform's `module_adapters`, the
  [SPI v1 slave](../../../firmware/platforms/stm32/spi_v1_slave/README.md) or the
  [I2C v1 target](../../../firmware/platforms/stm32/i2c_v1_slave/README.md), the
  link and stats tasks, and a console task.
- Each image runs one board, chosen when it is built (aux_controller/D-20,
  [The images](#the-images)).
- The app starts from its own [bootloader](#the-bootloader) at `0x08000000`, which
  can install a new app over the aux link (aux_controller/D-25 to
  aux_controller/D-30).
- Checks: `aux-f411` builds every image and both bootloaders with zero warnings;
  `aux-native` tests its pure parts.
- Build and flash commands: [development guide](../../../docs/development.md). The
  bench board: [bench](../../../docs/bench.md#stm32f411-aux-black-pill).

## Source map

**`include/aux_f411/`**, pure headers, built natively too:

| File | What |
|---|---|
| `clock_plan.hpp` | The PLL, bus dividers, voltage scale and flash wait states, checked at compile time with the H723's shared checks in `stm32_boot/clock_plan_checks.hpp` |
| `dfu_serial.hpp` | The serial ROM DFU reports, from the UID |
| `session_seed.hpp` | The session id's noise mix (aux_controller/D-13) |
| `f411_board.hpp` | `F411Board`: the common `Board` plus the SPI and I2C pins |

**`boards/blackpill.hpp`**, pure, tested in `aux-native` against the generated hwcaps
boards: `blackpillSpi()` (SPI2 on PB12-PB15, node id 0), `blackpillI2c(clock_hz)`
(I2C2 on PB10/PB3, 0x30 plus straps PB0/PB1, aux_controller/D-14) and `boardFor()`
(the image's board, aux_controller/D-20). All have the driver enable on PA10 and the
limits the STM32 TIM driver serves.

**`src/`**, the app:

| File | What |
|---|---|
| `startup.s` | Vector table and reset |
| `main.cpp` | The wiring, identity and console; `F411BootloaderEntry` and the handoff on the boot line |
| `app_descriptor.cpp` | The descriptor of the app and of the bootloader image, which the bootloader and DriveLink check (aux_controller/D-30, aux_controller/D-49) |
| `shared_region.cpp` | The shared block at the top of SRAM and the session id kept in it |
| `board_pins.cpp` | The pins both images set at boot, the LED and the clock-failure loop |
| `clocks.cpp` | Applies the clock plan |
| `device_identity.cpp`, `faults.cpp` | The device identity; the fault handlers |
| `f411_board_io.cpp` | `F411BoardIo`: the driver enable, straps, pin release and refused-open line |
| `runtime_transport.hpp` | The runtime's `Transport` over the RTOS-free SPI and I2C transports |
| `spi_transport.cpp`, `i2c_transport.cpp` | The transport over the SPI v1 slave with SPI2's vectors, and over the I2C v1 target with I2C2's |
| `transport_glue.hpp` | What the two share: the driver a vector serves, the reply load, the counters' names and the `LinkHooks` each image wakes |
| `session_noise.cpp` | The ADC noise for the session id |

**`src/`**, the bootloader's own:

| File | What |
|---|---|
| `boot_startup.s` | Copies the image to SRAM and runs it there |
| `boot_main.cpp` | The boot decision, the window, the update loop and the launch |
| `boot_no_channels.cpp` | Link-time stand-ins for the channel code the bootloader never runs, so it fits its 32 KB |

**Configuration and layout:**

| Path | What |
|---|---|
| `config/` | `stm32_device.h`, `FreeRTOSConfig.h` and `tusb_config.h` (the last two include the platform's shared config in `firmware/platforms/stm32/config/`), `usb_identity.h` |
| `memory_map.json` | The bootloader, record and app regions (aux_controller/D-25), the SRAM with the 64-byte shared block at its top, and each image's main stack; CMake checks it and generates `stm32f411_memory.ld` |
| `linker/` | `stm32f411_memory.ld.in` (the generated memory regions), `app.ld` (the app at `0x0800C000`, its descriptor in the first 4 KB) and `boot.ld` (the bootloader: stored in its 32 KB, run from SRAM) |
| `notices/` | The licence notices of the F4 vendor sources the image builds |

**What the build adds:**

- `protocol/`, `hwcaps/`, `aux_controller/common/`, `aux_controller/bootloader/` and
  `runtime/` (with its STM32 adapters);
- the platform's `boot/`, `usb/`, `gpio/`, `iwdg/`, `tim/` (with
  `tim_units_f411.cpp`), `module_adapters/`, `slave_buffers/`, `core_os/`
  (`memory.cpp`, `syscalls.cpp`), and `flash/` and `cortex_m/` (the bootloader);
- the image's link driver (`spi_v1_slave/` or `i2c_v1_slave/`, each with its
  `units_f411.cpp`);
- the `fw_update`, `link`, `os_base` and `rtos_util` components, and the vendored F4
  CMSIS, LL RCC, FreeRTOS and tinyusb.

## Clocks and memory

The 25 MHz crystal (Y2 on the WeAct schematic) through the PLL:

| Clock | Rate |
|---|---|
| PLL input, VCO | /25 = 1 MHz, x192 = 192 MHz |
| SYSCLK and HCLK | /2 = 96 MHz |
| USB | /4 = 48 MHz |
| APB1 (its timers), APB2 | 48 MHz (96 MHz), 96 MHz |

- Voltage scale 1 and 3 flash wait states.
- `initClocks()` raises the wait states before switching to the PLL and reads every
  step back with a bounded wait. If the crystal or the PLL does not start, or RCC
  reports rates other than the plan's, the board falls back to the HSI and blinks
  the LED fast, with no USB and no watchdog.
- The app runs from `0x0800C000` (sector 3, aux_controller/D-25); its `SystemInit`
  points `VTOR` there (`VECT_TAB_OFFSET`).
- SRAM: the main stack at the bottom (an overflow faults rather than corrupting
  `.data`), then `.data`, `.bss` and the 48 KiB FreeRTOS heap, which `malloc` and
  `free` use.
- The bootloader's main stack is 8 KB. The objects of its `main()`, about 19 KB, are
  static (static_analysis/D-46).
- The top 64 bytes of SRAM are the shared block, which neither image initializes:
  the bootloader's request word and handoff, and the last session id
  (aux_controller/D-13).

## Console

The board enumerates as a CDC device, `0x1209:0x000F` ("DriveLink WeAct BlackPill
STM32F411"; the H723 is `0x1209:0x0010`). Both IDs are reserved for testing, so
`DRIVELINK_F411_RELEASE_ARTIFACT` refuses a release build and the
[package records](../../../docs/development.md#firmware-packages) say that the packages aren't
for a public channel. On each USB connection and whenever a host
opens the port (DTR rising) it sends the identity line and the boot line, then any
start-up error the link had; tinyusb keeps them until a host reads them. Then it sends
a heartbeat line a second, and the runtime's three stats lines every 5 s
([stats.hpp](../../runtime/include/drivelink/aux_runtime/stats.hpp)):

```
DriveLink aux F411 version=0.3.2+g1234567 build=0123456789abcdef uid=<24 hex digits> dfu_serial=<12 hex digits>
aux boot board=blackpill-spi transport=spi node_id=0x00 straps=0x0 session=0x1a2b version=0.3.2 build_id=01234567 link=started
heartbeat up_ms=4000 heap_free=... stack_free console=... usb_cdc=... timer_service=... idle=...
aux link: cyc_good=... crc=... header=... ... wakes=... max_service_us=...
aux control: ticks=... missed=... max_lateness_us=... timer_errors=...
aux driver: transfers=... nss_falls=... not_armed=... rx_overrun=... dma_err=... spi_err=... no_edge=... reply_busy=... hal_write_err=... hal_open_fail=... stack_free link=... stats=...
```

On an I2C image the boot line adds `i2c_hz=`, the clock its exchange starts assume
(aux_controller/D-20), and the driver line has the I2C counters:

```
aux boot board=blackpill-i2c transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000 session=0x1a2b version=0.3.2 build_id=01234567 link=started
aux driver: requests=... partial=... rx_overflow=... rx_overrun=... bus_release=... berr=... arlo=... ovr=... resets=... start_fallback=... reply_busy=... hal_write_err=... hal_open_fail=... stack_free link=... stats=...
```

The boot line ends with the bootloader's handoff:

```
... link=started boot_csr=0x0e000000 window=0 requested=0 installed=0 sha_us=41230 image_bytes=76336 bootloader=0.3.2
```

| Field | Meaning |
|---|---|
| `link` | `started`, `board_check_failed` (the board file failed `checkBoard()`; no link) or `runner_failed` |
| `boot_csr` | RCC_CSR as the bootloader read it at the reset that led here (the bootloader clears the flags) |
| `window` | The 200 ms window was open |
| `requested` | The app had asked to stay in the bootloader |
| `installed` | This boot follows an update |
| `sha_us` | The image check's time |
| `bootloader` | The bootloader's version; `none`, ending the line, without a valid handoff |

- A start-up error prints as `aux error: <what>: err=<n>`, a refused channel open at
  START as `aux hal: motor 0 (PWM 0x06, DIR 0x05, 25000 Hz) refused: err=-16`.
- The console task and the stats task write whole lines under one lock, so their
  lines never interleave; a line that finds the port closed or its buffer full is
  dropped.
- `dfu_serial` is the serial ROM DFU reports for the same chip, which
  `bench_fw.py f411 --dfu` uses to pick the board.
- The PC13 LED (lit low) blinks once a second (on and off for half a second each).
- Any fault, stack overflow or failed allocation resets the MCU.

## The aux link

| | SPI image | I2C images |
|---|---|---|
| Bus | SPI2, AF5, mode 0 | I2C2, open-drain with no pull (the bus has its pull-ups) |
| Pins | PB12 (NSS), PB13 (SCK), PB14 (MISO), PB15 (MOSI) | PB10 (SCL, AF4), PB3 (SDA, AF9) |
| Node id | 0 | 0x30 plus the straps PB0 (+1) and PB1 (+2) |

- **Straps:** read once at boot with their pull-downs and then left analog
  (aux_controller/D-14; a jumper to 3V3 sets one, with the power off).
- Each image keeps the other's pins reserved.
- **Driver enable:** PA10, high enables, driven low at boot. The motor driver board
  needs a pull-down on it, as on every aux output: until then the pin floats.
- **Drive levels** ([PIN_DRIVE](../../../docs/protocol/aux-link.md#pin_drive)) cover
  MISO, SDA and SCL, in the app and the bootloader, and the app's channel outputs. All
  start at `medium`; `high` and `very_high` turn the I/O compensation cell on.
- **Channels** take the module pins of
  [the board table](../../../docs/boards/weact_blackpill_f411_aux_spi.md) on the
  timers CONFIGURE resolved; TIM5 is the system clock.
- **Identity (HELLO):** the repo version, the first four bytes of the ELF build id,
  `McuKind::Stm32f411`, the 12-byte UID and a session id that changes every boot
  (aux_controller/D-13: ADC noise of the temperature sensor and VREFINT, the clock
  start-up's cycle count, the TIM5 count at USB start and the UID, hashed, with the
  last boot's id from the shared block). The frame limits are the link's own
  ceilings.

| Task | Stack | Priority | Period |
|---|---|---|---|
| Link (`aux_link`) | 6 KiB | 25 (below USB and the timer service) | 1 kHz poll |
| Stats (`aux_stats`) | 4 KiB | 2 | 5 s |
| Console | 4 KiB | 2 | 250 ms |

## The images

`DRIVELINK_F411_LINK` (a CMake cache value) picks the board (aux_controller/D-20):

| Value | Bus clock | Build folder | Preset |
|---|---|---|---|
| `spi` (the default) | | `build/` | `f411` |
| `i2c` | 400 kHz | `build/i2c/` | `f411-i2c` |
| `i2c_100khz` | 100 kHz | `build/i2c-100khz/` | `f411-i2c-100khz` |

`bench_fw.py f411 --image` builds and flashes one. The normal `build/` refuses an I2C
link. The hang image ([Watchdog and bench mode](#watchdog-and-bench-mode)) starts no
link; its `spi` and `i2c` builds differ in the bootloader. The stamp beside the binary
names the link, so `bench_fw.py` refuses to flash an
image other than the one asked for.

On I2C (aux_controller/D-18, aux_controller/D-19; the driver's rules are in the
[I2C v1 target README](../../../firmware/platforms/stm32/i2c_v1_slave/README.md)):

- **The exchange start.** The transport takes the time of the request's first byte
  and of the read-address match and hands `aux_common::i2cExchangeStart()` the image's
  clock, as the S3 aux does. A start it cannot place falls back to the match and counts
  `start_fallback`. So DriveLink's `bus.i2c` must run at the image's clock: `i2c_hz=`
  in the boot line says which.
- **Every transfer ends in a reset.** The target resets I2C2 through SWRST at the end
  of every transfer addressed to it (the NACK of the read's last byte, a STOP, or a bus
  error), so the next read starts at the newest reply's first byte whatever the last one
  did. `resets` grows by one per exchange.
- **Stuck bus.** The link task's every wake (1 kHz) checks the bus: BUSY with no byte
  moving, or SCL low, for 20 ms resets the unit and lets go of SDA (`bus_release`).
- **Clock stretching** only from the read-address match until the reply's first byte is
  in DR; a read longer than the reply gets zeros.
- **Counters.** The driver's `requests` (requests handed to the link), `partial` (reads
  that took fewer bytes than the reply), `rx_overflow`, `rx_overrun`, `bus_release`,
  `berr`, `arlo`, `ovr`, `resets`, then the transport's `start_fallback` and
  `reply_busy` (a reply that found both TX buffers busy). On a clean bus only
  `requests` and `resets` grow; the bench's `steady` on I2C fails if `partial`,
  `rx_overflow`, `rx_overrun`, `bus_release`, `berr`, `arlo`, `ovr` or
  `start_fallback` grow.
- **Flashing on the bus.** The ROM bootloader is also an I2C2 target on PB10/PB3, at
  0x39 (AN2606); the straps never reach it. Flash with the main's aux buses idle
  ([bench](../../../docs/bench.md#stm32f411-aux-black-pill)).

## The bootloader

Two bare-metal bootloader images, one per bus (aux_controller/D-29):
`drivelink_f411_boot_spi` (built in the SPI folders) and `drivelink_f411_boot_i2c` (the
I2C ones; it serves 100 and 400 kHz). Each must fit sectors 0–1, and carries an image
descriptor named `f411_boot_spi` or `f411_boot_i2c`, stamped like the app's: DriveLink
writes it back [through the ROM bootloader](../../../docs/protocol/aux-update.md#recovery)
(aux_controller/D-49).

| Region | Sectors | Address | Size |
|---|---|---|---|
| Bootloader | 0–1 | `0x08000000` | 32 KB |
| Record | 2 | `0x08008000` | 16 KB |
| App | 3–7 | `0x0800C000` | 464 KB |

**Start:**

1. `boot_startup.s` copies the image into SRAM and runs it there, so flash erases stall
   nothing it runs.
2. Every boot takes the request in the shared block, reads and clears RCC_CSR
   (aux_controller/D-31) and quiets the core, since ROM DFU's Go gets here without a
   reset.
3. A `Launch` request then starts the app at once.
4. Otherwise it starts the 96 MHz clocks and TIM5, and checks the record, the app's
   SHA-256 and its vector table ([bootloader README](../../bootloader/README.md)).

It holds on no record, an interrupted update or a bad image. A pin reset alone holds for
the 200 ms window first (aux_controller/D-26), and ENTER_BOOTLOADER (the app's
`F411BootloaderEntry`) holds until BOOT_APP.

**Launch.** Every app start goes through a software reset with a `Launch` request and the
handoff written, so the app starts from a reset state.

**While it holds** it serves the aux link from a polling loop on its image's bus:

- HELLO reports `program = 1` and no channels, and the update requests install a new app
  (aux_controller/D-27).
- DriveLink's `link.aux` reports `AuxInBootloader` with a `BootloaderHold` record giving
  the reason (aux_controller/D-32).
- It reloads the IWDG and blinks the LED once a second, as the app does, but enumerates
  no USB port: a held board shows no CDC port.

**The record** is written only after the image's SHA-256, descriptor and vector table
check out. `bench_fw.py f411` writes one for the app it flashes
([bench](../../../docs/bench.md#stm32f411-aux-black-pill)).

## Watchdog and bench mode

- The IWDG times out after at least 1 s: 1 s at the datasheet's fastest LSI, up to about
  2.8 s at the slowest.
- The link task feeds it on every wake once it runs. Until then, or when the link does
  not start, the console task feeds it every 250 ms. So a hung link task resets the
  board within that time, and every output returns to its reset state.
- `DRIVELINK_F411_BENCH_STARTUP=hang`, built only in `build/startup-hang`, or
  `build/startup-hang-i2c` with the I2C bootloader (the normal `build` refuses it), starts no link and stops feeding after three heartbeats so the
  bench sees the IWDG reset.
- `bench_fw.py f411` stamps and checks the mode next to the binary
  (`drivelink_f411_app.bin.mode`).

## Rules

- Outputs stay off until DriveLink commands them: every channel pin is at reset until
  START opens it, opens are forced low, and the driver enable stays low until a channel
  needs it (the [common README](../../common/README.md)'s safety rules; ask before
  changing one).
- A closed channel's pins go back to analog, the STM32 reset state (aux_controller/D-11).
- No allocation, logging or blocking per exchange or in an interrupt; the `Hal`'s channel
  opens and closes at START are the exception, as on the S3.
- Pins at boot: PC13 (the LED), PA11/PA12 (USB), PA10 (the driver enable, low), and the
  link's pins: SPI2's four, or on I2C PB10/PB3 (with the unit off, its address not
  acknowledged, until the link commits its first reply) and the straps PB0/PB1 (read once
  with their pull-downs, then back to analog). The KEY on PA0, BOOT1 on PB2 and every
  channel pin stay at reset.
- Its pure parts stay in `include/aux_f411/` so `aux-native` tests them; the bootloader's
  in `aux_controller/bootloader/`.
- The bootloader stays inside its 32 KB, with no RTOS, USB or allocation
  (aux_controller/D-29); the build fails when it does not fit.
- No family `#ifdef` in shared sources: what is F4-only lives here or in the platform's
  `family/f4/` files.
- The platform's real-time rules hold
  ([firmware/CLAUDE.md](../../../firmware/CLAUDE.md)).
