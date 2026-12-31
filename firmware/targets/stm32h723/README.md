# STM32H723 target (`weact_mini_stm32h723`)

Bare-metal firmware target for the STM32H723VG on the WeAct MiniSTM32H723 V1.2.
It builds two images from [memory_map.json](memory_map.json):

- `drivelink_h723_loader`: the sector-0 bootloader and update engine
  (`0x08000000`, 128 KB).
- `drivelink_h723_app`: the main FreeRTOS application (`0x08020000`, 896 KB).

The drivers and shared layers are in
[`platforms/stm32/`](../../platforms/stm32/README.md).

## Source map

| Path | Holds |
|---|---|
| [`memory_map.json`](memory_map.json), [`linker/`](linker) | Flash, RAM and NOR layout, capture ring budget, boot ABI. CMake generates `stm32h723_memory.ld` and `target/memory_map.hpp` from the JSON, and `tools/bench_fw.py h723` reads it too |
| [`config/`](config) | Clock plan, NOR, USB identity, platform limits, tinyusb and FreeRTOS settings |
| [`bootloader/`](bootloader) | The loader and its update step |
| [`app/main.cpp`](app/main.cpp) | App startup, the module types and supervision |
| [`src/core_config.cpp`](src/core_config.cpp) | Core's platform settings |
| [`src/bus_irqs.cpp`](src/bus_irqs.cpp) | Interrupt routing to the bus and USART drivers |
| [`src/uart_link.cpp`](src/uart_link.cpp) | The UART host link |
| [`src/app_descriptor.cpp`](src/app_descriptor.cpp) | The app descriptor |
| [`notices/`](notices) | Third-party notices of the published firmware |

## Flash & RAM Partition

| Region | Base | Size | Purpose |
|---|---|---|---|
| `FLASH_LOADER` | `0x08000000` | 128 KB | Sector 0 loader and update engine, kept under 96 KB (changed only through ROM DFU) |
| `FLASH_APP` | `0x08020000` | 896 KB | Sectors 1–7 application (`SCB->VTOR = 0x08020000`) |
| `ITCM` | `0x00000000` | 64 KB | 32 B null guard at `0x00000000`; the loader's `.ramfunc` (flash erase and program loops) from `0x00000008` |
| `DTCM` | `0x20000000` | 128 KB | Main stack at the bottom growing toward `0x20000000` (overflow faults rather than corrupting `.data`/`.bss`), then `.data`/`.bss` |
| `AXISRAM` | `0x24000000` | 320 KB | `.axisram_bss`: the FreeRTOS `ucHeap` (240 KB), shared by the RTOS and C++ allocations, and the capture ring (64 KB). Zeroed before `__libc_init_array` |
| `D2_DMA` | `0x30000000` | 32 KB | D2 SRAM1+2 (`DRIVELINK_DMA_DATA` / `DRIVELINK_DMA_BUFFER`, Non-Cacheable, initialized before `__libc_init_array`) |
| `SRAM4_RET` | `0x38000000` | 4 KB | `.sram4_handoff` (primary and backup handoff records, ECC flush words and safe-mode crash counter), then `.sram4_retained` |
| `SRAM4_BDMA` | `0x38001000` | 12 KB | Reserved for D3 BDMA buffers |

## External NOR layout

The 8 MiB OCTOSPI1 device is separate from internal flash. The `nor.regions`
section of `memory_map.json` assigns:

| Region | Offset | Size | Use |
|---|---|---|---|
| `staging` | `0x000000` | 1 MiB | OTA upload target, written by the app |
| `previous` | `0x100000` | 1 MiB | The loader's backup of the running app, used for rollback |
| `boot_state` | `0x200000` | 64 KiB | Update journal: two 4 KiB sectors used ping-pong (multi_controller/D-145) |
| `reserved` | `0x210000` | 4.875 MiB | Unused |
| `bench_scratch` | `0x6F0000` | 64 KiB | Bench images |
| `kv` | `0x700000` | 1 MiB | littlefs KV |

- CMake checks sector alignment, region boundaries and image capacity before
  generating `target/memory_map.hpp`.
- The [board NOR configuration](config/nor_bus.hpp) supplies the six port-1 pin
  functions to the app and the loader. It derives each one's prescaler from its
  own clock and keeps SCK at or below 30 MHz.

## MPU Map (Cortex-M7)

[`mpu_config.cpp`](src/mpu_config.cpp) calls `stm32_cm7::initMpuAndCaches()`
([`cortex_m7/`](../../platforms/stm32/cortex_m7/README.md)), which first disables
and clears all 16 hardware MPU regions (`MPU->TYPE.DREGION`).

| Region | Address | Size | Permissions / XN | Attributes | Notes |
|---|---|---|---|---|---|
| 0 | `0x00000000` | 4 GB | No access, XN | Strongly Ordered | Background deny; blocks speculative reads to uninitialized OCTOSPI (`0x90000000`) and stops DTCM stack overflow below `0x20000000` |
| 1 | `0x08000000` | 1 MB | RO, exec | Normal WBWA | Internal Flash |
| 2 | `0x20000000` | 128 KB | RW, XN | Normal Non-Cacheable | DTCM (CPU-only `.data`/`.bss` and main stack) |
| 3 | `0x24000000` | 320 KB (`512 KB`, `SRD=0xE0`) | RW, XN | Normal WBWA | AXI SRAM (`ucHeap`) |
| 4 | `0x30000000` | 32 KB | RW, XN | Normal Non-Cacheable (`TEX=1,C=0,B=0,S=0`) | D2 SRAM1+2 DMA buffers |
| 5 | `0x38000000` | 16 KB | RW, XN | Normal Non-Cacheable | Full SRAM4 (4 KB handoff/retained + 12 KB BDMA) |
| 6 | `0x40000000` | 512 MB | RW, XN | Shareable Device | Peripheral registers |
| 7 | `0x1FF1E800` | 32 B | RO, XN | Strongly Ordered | 96-bit MCU UID |
| 15 | `0x00000000` | 32 B | No access, XN | Strongly Ordered | Null-pointer dereference guard in the highest region (cannot be overridden by lower regions) |

**Stack overflow:** crossing below `0x20000000` on exception entry fails stacking
and locks up the core until `IWDG1` resets it. No crash record is written.

## Clock Tree (`480 MHz`, VOS0, LDO)

[`target_config.hpp`](config/target_config.hpp) defines `kClockPlan` as
`constexpr`. It is verified at compile time and by the native tests
(`test_stm32_boot`).

| Part | Setting |
|---|---|
| Supply / VOS | Internal LDO (`PWR_CR3` written only by the app; the loader never touches it), VOS0 (no `CPU_FREQ_BOOST`) |
| HSE | `25 MHz` (from the board config) |
| `PLL1` | `M=5` (5 MHz ref, `Range4To8MHz`), `N=96` (480 MHz VCO, `Wide192To836MHz`), `P=1` (`480 MHz` SYSCLK/CPU), `Q=10` (`48 MHz` USB) |
| Bus dividers | `D1CPRE=/1` (480 MHz CPU), `HPRE=/2` (240 MHz AXI/AHB and timers), `D1PPRE/D2PPRE1/D2PPRE2/D3PPRE=/2` (120 MHz APB1–4) |
| Flash | `3` wait states (`FLASH_LATENCY_3`) and `WRHIGHFREQ = 3` |
| `PLL2` (multi_controller/D-163) | `M=5`, `N=160` (800 MHz VCO), `P=Q=10`: 80 MHz |
| `PLL3` | Off |

Kernel clocks:

| Peripherals | Source | Rate |
|---|---|---|
| `SPI1/2/3`, `SPI4/5` | `PLL2P`, `PLL2Q` | `80 MHz`, so a `bus.spi` reaches 10 MHz at /8 and 40 MHz at /2 |
| `I2C1/2/3/5`, `I2C4` | `PCLK1`, `PCLK4` | `120 MHz` |
| USART2/3, UART4/5/7/8 | `PCLK1` (USART234578SEL) | `120 MHz`, the reset choice |
| USART1/6/10, UART9 | `PCLK2` (USART16910SEL) | `120 MHz`, the reset choice |

- At 120 MHz every link rate from 115200 to 3 Mbaud is exact or under 0.01 % off.
- `initClocks()` checks every kernel clock against RCC, and `app/main.cpp` hands
  them to the SPI, I2C and USART drivers.
- The external NOR is on OCTOSPI1 and keeps its own clock.
- TIM5 is the monotonic clock and timer alarm: 1 MHz with a 32-bit counter. The
  board reserves it.

## Runtime Ownership & Memory Budget

`vTaskStartScheduler()` resets MSP to `_estack` (`0x20002000`), reclaiming
`main()`'s startup stack (`[0x20000000, 0x20002000)`) for interrupt handlers.
Objects referenced after scheduler start (such as `AppRuntime` and its
`StoppableTask` control object) must never reside on `main()`'s stack; they are
placed in static DTCM `.bss` outside the MSP region.

| Memory | Contents |
|---|---|
| Internal flash (`128 KB` + `896 KB`) | Loader about 32 KB, link-checked under 96 KB; app with Core about 325 KB, about 35 % of its slot |
| DTCM (`128 KB`) | `8 KB` main/ISR stack at the bottom (the loader's is `4 KB`), static runtime control (`AppRuntime`), `4 KB` TinyUSB CDC FIFOs (`.bss`, PIO mode), `.data`, `.bss` |
| AXI SRAM (`320 KB`) | `240 KB` FreeRTOS heap (`ucHeap`, multi_controller/D-120): task stacks, Link workspaces and pools, Core and its group slots, CoreLink and diag. The `64 KB` capture ring has its own region |
| D2 SRAM (`32 KB`) | `96 B` TinyUSB `CFG_TUD_MEM_SECTION` control/endpoint buffers (DWC2 DMA disabled) and `4,608 B` of SPI DMA buffers for two open `bus.spi` masters, all in `.dma_bss` |
| SRAM4 (`16 KB`) | `256 B` versioned `HandoffBlock`, ECC flush word, backup block, then the `16 B` safe-mode crash counter at offset 544; `12 KB` BDMA |

Task priorities (multi_controller/D-119, `stm32_core_os/priorities.hpp`), with
the fixed name `cli task-stats` prints and the minimum free stack measured with
factory loops only and with three saved mock modules:

| Task | Priority | Name in `task-stats` | Free stack (B) |
|---|---|---|---|
| Supervisor | 31 | `watchdog` | 2,704 |
| `timer_service` | 30 | `timer` | 2,780 |
| `usb_cdc` | 26 | `usb_service` | 2,624 |
| Link RX, TX | 25 | `link_rx`, `link_tx` | 2,744, 2,600 |
| Core loops | 1..20, their `priority` param | `core_loop_N` | 3,776 (`core_loop_0`), 3,828 (`core_loop_1`) |
| `core_cfg` | 4 | `core_cfg` | 4,792 |
| `diag` | 3 | `diag` | 2,276 |
| `h723_main` | 2 | `main` | 2,600 |

`cli heap-stats` gives the FreeRTOS heap's free, minimum and largest block.

## LED (`PE3`) & Key (`PC13`)

`PE3` (active-high user LED) encodes status via `stm32_boot::LedCode`:

| Blinks | Meaning |
|---|---|
| 1 blink / 1 s (`120 ms` on) | Healthy heartbeat |
| 2 blinks | `LoaderNoValidApp` (no valid app in Sector 1) |
| 3 blinks | `ClockInitFail` |
| 4 blinks | `CrashHardFault` |
| 5 blinks | `CrashMemManage` |
| 6 blinks | `CrashBusFault` |
| 7 blinks | `CrashUsageFault` (bench fault image) |
| 8 blinks | `CrashWatchdog` (`RCC_RSR_IWDG1RSTF`) |
| 9 blinks | `CrashOther` (`Assert`, an unexpected exception or NMI, or a crash without a record), or an app whose startup health was not reached |
| 10 blinks | `LoaderImageCorrupt` (the installed app fails its check and no NOR copy could restore it) |
| 11, 12, 13 blinks | Self-test images only: pass, fail, timing fail |
| 14 blinks | `LoaderNoAppNorFail` (no valid app and the external NOR did not answer) |
| 15 blinks | `LoaderTooOld`, shown by the app: the loader that launched it declares an older boot ABI than the app needs (see [Loader and app pairing](#loader-and-app-pairing)) |
| Steady `400 ms` on, `100 ms` off | `UpdateInstalling` (the loader is copying an update into internal flash) |
| Steady `100 ms` on, `400 ms` off | `UpdateRollingBack` (the loader is restoring the previous app) |
| 2 Hz (`250 ms` on/off) | `LinkRecovery`: a K1 recovery trial runs on USB (see [Host link](#host-link-usb-cdc-or-uart)) |
| Fast 10 Hz (`50 ms` on/off) | `DfuArming` (K1 held `1.5–2.0 s`), or the `0.5 s` window after an NRST that ends a hold: a second NRST inside it requests ROM DFU (multi_controller/D-150) |

K1 (`PC13`):

| Gesture | Effect |
|---|---|
| Held for two seconds, at any time (also in a loader hold or `LoaderTooOld`) | Requests ROM DFU and resets |
| Pressed at reset and released within 1.5 s | A USB recovery trial (see [Host link](#host-link-usb-cdc-or-uart)) |

## Updates and recovery

The loader runs the shared update engine (`fw_update`, multi_controller/D-142)
before the startup guard. It reads the boot-state journal from the NOR on HSI
64 MHz (NOR prescaler 2) and acts on it:

- **Idle:** launches the app after the hardware CRC check
  (multi_controller/D-143).
- **Install requested** (the app journalled an OTA commit): copies the running
  app to `previous`, programs the staged image into sectors 1–7, checks it,
  flips the generation bit (the logical slot) and starts it once, pending
  confirmation (multi_controller/D-141). CONFIRM in the app makes it the
  baseline.
- **Trial without confirmation** (the reset after an unconfirmed boot): restores
  `previous`, flips the bit back and launches the old app.
- **Interrupted install or rollback** (a power cut): resumes from the last
  journalled 128 KB sector. A NOR copy is used only while the journal shows one
  of these in progress (multi_controller/D-144); otherwise a damaged internal app
  holds.

Rules around it:

- An image the engine changed starts with a clear startup guard. A rejected
  staged image (wrong board, failed SHA-256 or vector table) is journalled and
  the old app keeps running.
- Erase and program loops run from ITCM and refresh the IWDG. Their waits are
  bounded, so a wedged flash interface fails the step instead of hanging.
- Before the launch the loader resets OCTOSPI1, its I/O manager and the GPIO
  ports it used, so the app starts from reset state.
- If the NOR does not answer, the loader launches a valid internal app and
  otherwise holds at 14 blinks.
- The loader marks the handoff record before the engine runs. After two boots in
  a row that a fault or watchdog reset cut short inside the engine, it skips the
  engine and holds at the fault's LED code instead of resetting forever. A pin
  reset or power cycle tries again.
- ROM DFU (K1 for two seconds, or BOOT0) recovers an erased or damaged app. On the bench
  `hil.py recover` can also do it [over ST-Link](../../../docs/bench.md#h723-recovery).

**Double NRST into ROM DFU (multi_controller/D-150).** Before any hold (2, 7, 8,
10 or 14 blinks, the 3-fault and 3-hang holds included) the loader marks the hold
in the SRAM4 handoff record. A pin reset that finds the mark opens a `0.5 s`
window showing the DFU arming pattern. A second pin reset inside it enters ROM
DFU; otherwise the loader clears the mark and tries again. Power-on, software,
watchdog and low-power resets ignore the mark. The RP2350 fixture sends the two
pulses `0.2 s` apart on the bench; by hand, two quick NRST presses do the same.

**Resumed step (multi_controller/D-154).** When the loader resumed an interrupted
install or rollback, it records the journal phase and the 128 KB sector in the
handoff record. The app reports the warning diag `OtaLoaderResumed` once at boot
(arg0 1 install or 2 rollback, arg1 the phase and sector). The journal cannot
tell a cut from one other case: a finished install whose Trial record failed to
write twice also resumes, in phase 3 with the sector past the image.

## Loader and app pairing

The loader keeps a 12-byte loader descriptor at `loader_descriptor.offset`
(`0x08000400`) in sector 0, after its vector table: the magic `DLLOADR\n`, format
1, its boot ABI and two zero bytes
([loader_descriptor.hpp](../../platforms/stm32/boot/include/stm32_boot/loader_descriptor.hpp)).

- Readers check only the magic, a nonzero format and the boot ABI. A later format
  must keep the first ten bytes as they are and may use the last two, so apps
  built earlier still read the ABI.
- The boot ABI, `loader_descriptor.boot_abi` in `memory_map.json`, numbers the
  loader-app contract: the handoff record and its flags, the IWDG and the
  peripheral state at launch, and the startup guard.
- Raise it when an app built after the change cannot run under a loader built
  before it. A loader keeps the older contracts, so it runs any app that needs
  its ABI or a lower one.

**The app's check.** Before it touches the IWDG, the clocks or the NOR, the app
reads the descriptor of the loader that launched it. A loader without a
descriptor (boot ABI 0) or with a lower ABI makes the app hold on `LoaderTooOld`
(15 blinks).

- It refreshes the IWDG, so the code stays up and the startup guard counts no
  failure. K1 for two seconds still enters ROM DFU.
- NRST after an OTA install rolls back to the previous app, because the app never
  confirmed.
- An app written over DFU needs the loader written with it:
  `bench_fw.py h723 --erase`. Every board needs one full flash to get a loader
  with the descriptor.

**The tools' check.** `bench_fw.py h723 --app-only` (with `--port` or
`--via-port --dfu`) and the HIL DFU writer read the descriptor over ROM DFU
before they write anything. If the loader is too old, they stop with the board
still in ROM DFU and name the full flash to run. An app-only update over OTA
cannot read sector 0; there the app's hold is the guard.

## Startup

**Startup guard.** The loader starts the software IWDG immediately before it
transfers control to a valid app.

- If the app faults or the watchdog resets it before startup health is committed,
  the loader retries. At the third consecutive failure it holds at the retained
  fault's LED code.
- The app commits startup health after Core, CoreLink and Reporter start, and
  after Link RX/TX, USB, the timer service and applicable Core workers complete a
  pass, within 2 s. A service startup failure keeps the loader guard pending and leaves
  healthy recovery services available.
- NRST clears the startup attempt count and retries without erasing retained
  crash history. Intentional application reboots preserve crash history.
- Entering ROM DFU via BOOT0 and returning via programmer Go (`-s 0x08000000`)
  normalizes through a clean hardware reset, clears the startup failure guard,
  and launches the newly flashed app while retaining historical crash records.
- The loader prefers the committed primary record and falls back to a flushed
  backup during a torn update. Match the loader and app when running bench images
  so both use the same retained-record publication protocol.

**Order in `app/main.cpp`:**

1. MPU and caches, fault handlers, board IO, the loader's boot ABI check.
2. Clocks, the handoff record, TIM5. The drivers get the plan's timer, SPI, I2C
   and USART kernel clocks, the board's timers are reserved (TIM5, the system
   clock) and the backends get the MCU pin table.
3. Diag, the crash counter, littlefs, the boot plan, the timer service.
4. The host link (USB with its loss hook, or the UART).
5. Core (`bringUp()`, `start()`), CoreLink (which owns the time responder) and
   the diag Reporter (multi_controller/D-117, multi_controller/D-118).
6. The startup health commit.

A core that fails to start is reported and left out; USB, diag and the K1 DFU
hold keep working. The app supervises the main, USB, Link, timer service and
periodic workers with IWDG.

## Modules and buses

The H723 registers the 16 types of
[module_catalog](../../components/module_catalog/README.md) in
`app/main.cpp`: the four mocks,
`controller.cascade_pid`, `actuator.pwm_dir`, `feedback.quadrature`,
`actuator.servo_pwm`, `imu.i2c`, `bus.spi`, `bus.i2c`, `link.aux`, the three aux
types and `controller.aux_cascade_pid`.

- The pin types' backends are
  [`module_adapters`](../../platforms/stm32/module_adapters/README.md) over the
  [TIM driver](../../platforms/stm32/tim/README.md).
- The buses run on [`bus_master`](../../platforms/stm32/bus_master/README.md)
  over the [I2C](../../platforms/stm32/i2c_v2/README.md) and
  [SPI](../../platforms/stm32/spi_h7/README.md) drivers. `imu.i2c` uses the I2C
  master owned by its `bus.i2c` instance.
- `src/bus_irqs.cpp` routes the I2C1–5 event and error lines, SPI1–5, the DMA1
  streams 0–7 and DMA2 streams 0–1, and every USART/UART (for the UART link,
  priority 5) to the drivers.
- The bus drivers enable each line at priority 6 when a unit opens (numerically
  at least `configMAX_SYSCALL_INTERRUPT_PRIORITY`, 5) and disable it when the
  unit closes. TIM5 and USB stay at 5.
- SPI6 (BDMA) is refused, and the WeAct board file reserves it too
  (multi_controller/D-164).

## USB CDC

The board runs TinyUSB CDC ACM at full speed on USB1 OTG HS with the internal PHY
and a 48 MHz PLL1Q clock. The shared
[`stm32_usb`](../../platforms/stm32/usb/README.md) driver owns enumeration,
serializes access to TinyUSB, and documents the lifecycle and the restart.

- The VID/PID `1209:0010` is shared and reserved for private development
  ([the pid.codes terms](https://pid.codes/1209/0010/)). A release package would
  have to opt into `DRIVELINK_H723_RELEASE_ARTIFACT`, which currently rejects
  distribution; `tools/package_h723.py` builds only the development package
  (multi_controller/D-105).
- The descriptors say `DriveLink` and `DriveLink WeAct MiniSTM32H723` and use 24
  lowercase hex digits of the MCU UID as the serial.
- The board has no VBUS sense input. The link observes bus events and ignores
  DTR.
- A USB loss (bus reset, suspend, unplug, unmount, event-queue overflow) closes
  the connection first and then disarms from the loss hook
  (multi_controller/D-114). Each loss that disarmed an armed core reports one
  `core.UsbLinkLost`.
- REBOOT_TO_LOADER reboots through the handoff's DFU request into ROM DFU;
  `tools/bench_fw.py h723 --via-port COM<n>` uses it.

## Host link: USB CDC or UART

The board offers two host links (multi_controller/D-169): its USB CDC (the
default) and a UART on PD8 TX / PD9 RX (USART3, AF7), for a Pi's GPIO UART. The
saved system setting `link.transport` (`uart` or `usb_cdc`) picks one at boot,
with `link.baud` (UART only) and `link.tx_pin`/`link.rx_pin`. Their defaults come
from the board file: Core builds the running system descriptor with them
(`core::systemTypeFor`), so a USB-linked H723 describes `usb_cdc` and PD8/PD9.

- **Change:** stage, SAVE and REBOOT. A change of transport runs on the 120 s
  trial (the pins window). A host on the new transport must send LINK_CONFIRM in
  time, or the board reboots to its confirmed link and reports
  `core.LinkReverted` (arg0 0 when that is USB). The UART pins are closed to
  modules only while a UART link runs or is saved; a USB link leaves PD8/PD9 as
  module pins.
- **Open:** `app/main.cpp` opens the running transport. If the UART cannot open
  (no unit for the pins, a rate the kernel clock cannot make), it falls back to
  the confirmed link and then to USB (`core.LinkReverted` cause 3). USB CDC, its
  loss hook and its watchdog participant exist only while USB is the link.
- **UART driver:** [`usart`](../../platforms/stm32/usart/README.md), FIFOs and
  interrupts at priority 5, no DMA (multi_controller/D-172), with 4 KiB RX and TX
  rings. `src/uart_link.cpp` is the `ByteTransport` over it. It finds the unit
  and alternate function from the MCU pin table, so any USART pin pair the board
  accepts works. Overruns, ring overflows and line errors count in the runtime
  statistics; the shared scanner keeps the bytes it has.
- **K1 recovery (multi_controller/D-170):** K1 pressed at reset and released
  within 1.5 s starts a factory-link trial: USB CDC runs for 120 s whatever is
  saved, and the LED shows `LinkRecovery`. LINK_CONFIRM on USB makes USB the
  confirmed link. Without it the board reboots to its confirmed link. Nothing
  else is written, except that a saved link change not tried yet is dropped. Held
  1.5 to 2 s it shows `DfuArming`; at 2 s it requests ROM DFU. ROM DFU cannot
  clear the link record (it is on the external NOR), so this gesture is how a
  UART-linked board with no UART host gets USB back.
- **Trial guard:** if a trial is still running 10 s after its window, the
  supervision loop reboots (`core::linkTrialAbandoned`, shared with the S3).

## App descriptor

The descriptor in the first 4 KB of the app (`src/app_descriptor.cpp`) is stamped
after the link with the ELF's SHA-256 and build id
(`tools/stamp_h723_descriptor.py`), before the build-mode record hashes the
image. The app publishes that SHA to the handoff at boot, so a crash record names
the image that crashed (multi_controller/D-116), and `tools/jtag.py decode` finds
its ELF.

A loader whose journal records an install holds at `CorruptImage` when it cannot
read the app's descriptor format. Recover with a full ROM DFU flash of the loader
and app: `python tools/bench_fw.py h723 --erase`.

## Build & Bench Flash

```powershell
# Validation build (configure + zero-warning Ninja build for loader & app)
python tools/validate.py --only fw-h723

# Build and flash over USB ROM DFU (WeAct BOOT0 held while resetting or after K1 >= 2 s hold)
python tools/bench_fw.py h723 --start

# Update a running app over OTA (app only, normal image); falls back to DFU when OTA is unavailable
python tools/bench_fw.py h723 --app-only --via-port COM<n>

# Flash a running app over DFU instead: REBOOT_TO_LOADER, then the ROM DFU device whose serial matches its UID
python tools/bench_fw.py h723 --app-only --via-port COM<n> --dfu

# Loader and app on a running board: always DFU
python tools/bench_fw.py h723 --via-port COM<n>

# Development package (loader, app, memory map, DFU and OTA instructions) in build/firmware-h723/
python tools/validate.py --only fw-h723-package

# A bench image, here crash
python tools/bench_fw.py h723 --app-only --erase --startup-test crash

# The fixture-driven recovery cases (WeAct NRST on Pico GP22, PE3 read on GP26)
python tools/hil.py run h723 recovery
```

- `--app-only --via-port` and the H723 HIL runner update the app over OTA when
  the board allows it and fall back to ROM DFU otherwise (multi_controller/D-146).
  DFU keeps the logical slot.
- `tools/package_h723.py` uses the shared test VID/PID, so its package is not a
  release artifact.
- Bench images (`--startup-test`, `DRIVELINK_H723_BENCH_STARTUP`) are `fault`,
  `hang`, `selftest`, `starve`, `late-start`, `tim5-stall`, `crash` (adds
  BenchCrash and BenchStall) and `variant` (the normal app with "+b" in its
  version, image B of the OTA case and the recovery cases). Each has its own build directory, and
  the normal one refuses a bench mode. The runner builds and checks them all:
  `crash` in `tools/hil.py run h723 safety`, `variant` in `update` and `recovery`, the others
  in the group `recovery`.

Bench procedure: [STM32H723 bare-board checks](../../../docs/bench.md#stm32h723-bare-board-checks).
