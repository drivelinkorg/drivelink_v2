# STM32H723 Target (`weact_mini_stm32h723`)

Bare-metal firmware target for the DriveLink STM32H723VG (WeAct MiniSTM32H723 V1.2).
Builds two images from [memory_map.json](memory_map.json):

- `drivelink_h723_loader` — minimal sector-0 bootloader (`0x08000000`, 128 KB).
- `drivelink_h723_app` — main FreeRTOS application (`0x08020000`, 896 KB).

## Flash & RAM Partition

Defined once in [memory_map.json](memory_map.json), including the capture ring
budget. CMake generates
`stm32h723_memory.ld` and `target/memory_map.hpp`, and `tools/bench_fw.py h723`
reads the same JSON.

| Region | Base | Size | Purpose |
|---|---|---|---|
| `FLASH_LOADER` | `0x08000000` | 128 KB | Sector 0 loader and update engine, kept under 96 KB (changed only through ROM DFU) |
| `FLASH_APP` | `0x08020000` | 896 KB | Sectors 1–7 application (`SCB->VTOR = 0x08020000`) |
| `ITCM` | `0x00000000` | 64 KB | 32 B null guard at `0x00000000`; the loader's `.ramfunc` (flash erase and program loops) from `0x00000008` |
| `DTCM` | `0x20000000` | 128 KB | Main stack at bottom growing toward `0x20000000` (overflow faults rather than corrupting `.data`/`.bss`), then `.data`/`.bss` |
| `AXISRAM` | `0x24000000` | 320 KB | `.axisram_bss` including FreeRTOS `ucHeap` (240 KB) and capture ring (64 KB), shared by the RTOS and C++ allocations, zeroed before `__libc_init_array` |
| `D2_DMA` | `0x30000000` | 32 KB | D2 SRAM1+2 (`DRIVELINK_DMA_DATA` / `DRIVELINK_DMA_BUFFER`, Non-Cacheable, initialized before `__libc_init_array`) |
| `SRAM4_RET` | `0x38000000` | 4 KB | `.sram4_handoff` (primary and backup handoff records, ECC flush words and safe-mode crash counter) followed by `.sram4_retained` |
| `SRAM4_BDMA` | `0x38001000` | 12 KB | Reserved for D3 BDMA buffers (M11) |

## External NOR layout

The 8 MiB OCTOSPI1 device is separate from internal flash. The
`nor.regions` section in `memory_map.json` assigns:

| Region | Offset | Size | Use |
|---|---|---|---|
| `staging` | `0x000000` | 1 MiB | OTA upload target, written by the app |
| `previous` | `0x100000` | 1 MiB | The loader's backup of the running app, used for rollback |
| `boot_state` | `0x200000` | 64 KiB | Update journal: two 4 KiB sectors used ping-pong (multi_controller/D-145) |
| `bench_scratch` | `0x6F0000` | 64 KiB | Bench images |
| `kv` | `0x700000` | 1 MiB | littlefs KV | CMake checks sector alignment, region boundaries
and image capacity before generating `target/memory_map.hpp`.
The [board NOR configuration](config/nor_bus.hpp) supplies the six port-1
pin functions and derives the prescaler from the H723 clock plan. The app
and a future loader can share it with their own clock and wait functions.

## MPU Map (Cortex-M7)

Configured from `target_stm32h723::initMpuAndCaches()` in [mpu_config.cpp](src/mpu_config.cpp)
via `stm32_cm7::initMpuAndCaches()` ([mpu_cache.cpp](../../platforms/stm32/cortex_m7/src/mpu_cache.cpp)),
which first disables and clears all 16 hardware MPU regions (`MPU->TYPE.DREGION`):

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
| 15 | `0x00000000` | 32 B | No access, XN | Strongly Ordered | Null-pointer dereference guard in highest region (cannot be overridden by lower regions) |

> [!NOTE]
> Note on stack overflow: crossing below `0x20000000` on exception entry fails stacking and locks up the core until `IWDG1` resets it (no crash record is written).

## Clock Tree (`480 MHz`, VOS0, LDO)

Defined in [target_config.hpp](config/target_config.hpp) as `constexpr` `kClockPlan` and verified at compile time and by native tests (`test_stm32_boot`):

- **Supply / VOS:** Internal LDO (`PWR_CR3` written only by the app; loader never touches it), VOS0 (no `CPU_FREQ_BOOST`).
- **HSE:** `25 MHz` (from board config), `PLL1`: `M=5` (5 MHz ref, `Range4To8MHz`), `N=96` (480 MHz VCO, `Wide192To836MHz`), `P=1` (`480 MHz` SYSCLK/CPU), `Q=10` (`48 MHz` USB).
- **Bus dividers:** `D1CPRE=/1` (480 MHz CPU), `HPRE=/2` (240 MHz AXI/AHB & timers), `D1PPRE/D2PPRE1/D2PPRE2/D3PPRE=/2` (120 MHz APB1–4).
- **Flash:** `3` wait states (`FLASH_LATENCY_3`) and `WRHIGHFREQ = 3`.
- **PLL2 (M11, multi_controller/D-163):** `M=5`, `N=160` (800 MHz VCO), `P=Q=10`: the `80 MHz` kernel clock of `SPI1/2/3` (`PLL2P`) and `SPI4/5` (`PLL2Q`), so a `bus.spi` reaches 10 MHz at /8 and 40 MHz at /2. I2C1/2/3/5 keep `PCLK1` and I2C4 `PCLK4` (`120 MHz`). The USARTs keep their reset kernel clocks (M14): USART2/3 and UART4/5/7/8 on `PCLK1` (USART234578SEL) and USART1/6/10 and UART9 on `PCLK2` (USART16910SEL), both `120 MHz`, where every link rate from 115200 to 3 Mbaud is exact or under 0.01 % off. `initClocks()` checks every kernel clock against RCC, and `app/main.cpp` hands them to the SPI, I2C and USART drivers. `PLL3` stays off; the external NOR is on OCTOSPI1 and keeps its own clock.
- **Monotonic clock and timer alarm:** TIM5 runs at 1 MHz with a 32-bit
  counter. The board reserves TIM5, and TIM6 is available for a later backend.

## Runtime Ownership & Memory Budget

`vTaskStartScheduler()` resets MSP to `_estack` (`0x20002000`), reclaiming
`main()`'s startup stack (`[0x20000000, 0x20002000)`) for interrupt handlers.
Objects referenced after scheduler start (such as `AppRuntime` and its
`StoppableTask` control object) must never reside on `main()`'s stack; they are
placed in static DTCM `.bss` outside the MSP region.

| Budget Region | Capacity | Current Allocation |
|---|---|---|
| Internal flash (`FLASH_LOADER` + `FLASH_APP`) | `128 KB` + `896 KB` | Sector-0 loader with the update engine (`~32 KB`, link-checked under 96 KB) + app with Core (`~325 KB`, ~35% of app slot) |
| DTCM (`128 KB`) | `8 KB` MSP + `.data`/`.bss` | `8 KB` main/ISR stack at bottom + static runtime control (`AppRuntime`), `4 KB` TinyUSB CDC FIFOs (`.bss`, PIO mode), `.data`, `.bss` |
| AXI SRAM (`320 KB`) | `240 KB` heap + `64 KB` capture ring | FreeRTOS heap (`ucHeap`, multi_controller/D-120; 224 KB until M11 added 16 KB for the bus layout): task stacks, Link workspaces and pools, Core and its group slots, CoreLink and diag; the capture ring has its own region. Measured `cli heap-stats`: `58,112 B` free/min/largest (factory loops-only), `55,688 B` free/min (`55,656 B` largest) with 3 saved mock modules (`53,592 B` min across REVERT), `57,424 B` steady across USB restarts, `50,688 B` min during `selftest` (all measured at 224 KB) |
| D2 SRAM (`32 KB`) | `32 KB` Non-Cacheable | `96 B` TinyUSB `CFG_TUD_MEM_SECTION` control/endpoint buffers (`.dma_bss`; DWC2 DMA disabled), and `4,608 B` of SPI DMA buffers for two open `bus.spi` masters (`.dma_bss`, M11) |
| SRAM4 (`16 KB`) | `4 KB` retained + `12 KB` BDMA | `256 B` versioned `HandoffBlock`, ECC flush word, backup block, then the `16 B` safe-mode crash counter at offset 544 |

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
| 9 blinks | `CrashOther` (`Assert`) |
| 10 blinks | `LoaderImageCorrupt` (the installed app fails its check and no NOR copy could restore it) |
| 14 blinks | `LoaderNoAppNorFail` (no valid app and the external NOR did not answer) |
| 15 blinks | `LoaderTooOld`, shown by the app: the loader that launched it declares an older boot ABI than the app needs (see [Loader and app pairing](#loader-and-app-pairing)) |
| Steady `400 ms` on, `100 ms` off | `UpdateInstalling` (the loader is copying an update into internal flash) |
| Steady `100 ms` on, `400 ms` off | `UpdateRollingBack` (the loader is restoring the previous app) |
| 2 Hz (`250 ms` on/off) | `LinkRecovery`: a K1 recovery trial runs on USB (see [Host link](#host-link-usb-cdc-or-uart)) |
| Fast 10 Hz (`50 ms` on/off) | `DfuArming` (K1 held `1.5–2.0 s`; hold `>= 2.0 s` requests ROM DFU + resets). Also the `0.5 s` window after an NRST that ends a hold: a second NRST inside it requests ROM DFU (multi_controller/D-150) |

Self-test images also use 11 to 13 blinks for their pass and fail results.

## Updates and recovery

The loader runs the shared update engine (`fw_update`, multi_controller/D-142) before the
startup guard. It reads the boot-state journal from the NOR on HSI 64 MHz
(NOR prescaler 2) and acts on it:

- **Idle:** launches the app after the hardware CRC check (multi_controller/D-143).
- **Install requested** (the app journalled an OTA commit): copies the
  running app to `previous`, programs the staged image into sectors 1–7,
  checks it, flips the generation bit (the logical slot) and starts it once,
  pending confirmation (multi_controller/D-141). CONFIRM in the app makes it the baseline.
- **Trial without confirmation** (the reset after an unconfirmed boot):
  restores `previous`, flips the bit back and launches the old app.
- **Interrupted install or rollback** (a power cut): resumes from the last
  journalled 128 KB sector. A NOR copy is used only while the journal shows
  one of these in progress (multi_controller/D-144); otherwise a damaged internal app holds.

An image the engine changed starts with a clear startup guard. A rejected
staged image (wrong board, failed SHA-256 or vector table) is journalled and
the old app keeps running. Erase and program loops run from ITCM and refresh
the IWDG. Before the launch the loader resets OCTOSPI1, its I/O manager and
the GPIO ports it used, so the app starts from reset state. If the NOR does
not answer, the loader launches a valid internal app as before and otherwise
holds at 14 blinks. The loader marks the handoff record before the engine
runs; after two boots in a row that a fault or watchdog reset cut short
inside the engine, it skips the engine and holds at the fault's LED code
instead of resetting forever. A pin reset or power cycle tries again. Erase
and program waits are bounded, so a wedged flash interface fails the step
instead of hanging. ROM DFU (K1 for two seconds, or BOOT0) recovers an erased
or damaged app.

**Double NRST into ROM DFU (multi_controller/D-150).** Before any hold (2, 7, 8, 10 or 14
blinks, the 3-fault and 3-hang holds included) the loader marks the hold in
the SRAM4 handoff record. A pin reset that finds the mark opens a `0.5 s`
window showing the DFU arming pattern. A second pin reset inside it enters
ROM DFU; otherwise the loader clears the mark and tries again as before.
Power-on, software, watchdog and low-power resets ignore the mark. The RP2350 fixture
sends the two pulses `0.2 s` apart on the bench; by hand, two quick NRST
presses do the same.

**Resumed step (multi_controller/D-154).** When the loader resumed an interrupted install or
rollback, it records the journal phase and the 128 KB sector in the handoff
record, and the app reports the warning diag `OtaLoaderResumed` once at boot
(arg0 1 install or 2 rollback, arg1 the phase and sector). The journal cannot
tell a cut from one other case: a finished install whose Trial record failed
to write twice also resumes, in phase 3 with the sector past the image.

`bench_fw.py h723 --app-only --via-port` and the H723 HIL runner update the
app over OTA when the board allows it and fall back to ROM DFU otherwise
(multi_controller/D-146). DFU keeps the logical slot. `tools/package_h723.py` builds the
development package; it uses the shared test VID/PID, so it is not a
release artifact (multi_controller/D-105).

## Loader and app pairing

The loader keeps a 12-byte loader descriptor at `loader_descriptor.offset`
(`0x08000400`) in sector 0, after its vector table: the magic `DLLOADR\n`,
format 1, its boot ABI and two zero bytes
([loader_descriptor.hpp](../../platforms/stm32/boot/include/stm32_boot/loader_descriptor.hpp)).
Readers check only the magic, a nonzero format and the boot ABI. A later
format must keep the first ten bytes as they are and may use the last two,
so apps built earlier still read the ABI.
The boot ABI, `loader_descriptor.boot_abi` in `memory_map.json`, numbers
the loader-app contract: the handoff record and its flags, the IWDG and the
peripheral state at launch, and the startup guard. Raise it when an app
built after the change cannot run under a loader built before it. A loader
keeps the older contracts, so it runs any app that needs its ABI or a lower
one.

Before it touches the IWDG, the clocks or the NOR, the app reads the
descriptor of the loader that launched it. A loader from before the
descriptor (boot ABI 0) or with a lower ABI makes the app hold on
`LoaderTooOld` (15 blinks). It refreshes the IWDG, so the code stays up and
the startup guard counts no failure. K1 for two seconds still enters ROM DFU.
NRST after an OTA install rolls back to the previous app, because the app
never confirmed. An app written over DFU needs the loader written with it:
`bench_fw.py h723 --erase`.

`bench_fw.py h723 --app-only` (with `--port` or `--via-port --dfu`) and the
HIL DFU writer read the descriptor over ROM DFU before they write anything.
If the loader is too old, they stop with the board still in ROM DFU and name
the full flash to run. An app-only update over OTA cannot read sector 0;
there the app's hold is the guard.

Boot ABI 1 is the first numbered contract. Before it, an app built after M9c
(`1c674ab`) held at 8 blinks under the V9 loader (`2aa6a2a`, before M9c) on
the bench, after three watchdog resets, and a full flash fixed it. The code
showed no cause, and the bench check was not repeated. Every board needs one
full flash to get a loader with the descriptor.

## Startup and USB CDC

The loader starts the software IWDG immediately before it transfers control
to a valid app. If the app faults or the watchdog resets it before startup
health is committed, the loader retries. At the third consecutive failure the
loader holds at the retained fault's LED code. The
app commits startup health after Core, CoreLink and Reporter start, and after
Link RX/TX, USB, the timer service and applicable Core workers complete a
pass. A service startup failure keeps the loader guard pending and leaves
healthy recovery services available. Holding K1 for two seconds requests ROM DFU. NRST clears the startup attempt count
and retries without erasing retained crash history. Entering ROM DFU via BOOT0
and returning via programmer Go (`-s 0x08000000`) normalizes through a clean
hardware reset, clears the startup failure guard, and launches the newly
flashed app while retaining historical crash records. Intentional application
reboots preserve crash history. The loader prefers the committed primary
record and falls back to a flushed backup during a torn update. Match the loader and app when running bench images so both use
the same retained-record publication protocol.

The board runs TinyUSB CDC ACM at full speed on USB1 OTG HS with the internal
PHY and a 48 MHz PLL1Q clock. The VID/PID `1209:0010` is shared and reserved
for private development. The descriptors say `DriveLink` and
`DriveLink WeAct MiniSTM32H723` and use 24 lowercase hex digits of the MCU UID
as the serial. A release package would have to opt into
`DRIVELINK_H723_RELEASE_ARTIFACT`, which currently rejects distribution;
`tools/package_h723.py` builds only the development package (multi_controller/D-105). See [the pid.codes terms](https://pid.codes/1209/0010/).

The USB service task (the shared `stm32_usb` UsbCdc in
`firmware/platforms/stm32/usb/`, with the H7 part in its `src/family/h7/`)
owns enumeration and serializes access to TinyUSB.
The USB lifecycle state machine (`stm32_usb::UsbLifecycle`) tracks
`Unconfigured`, `Configuring`, `Active`, `Invalidated`, and `Restarting` states
and observes events in both `OTG_HS_IRQHandler` and TinyUSB's
`dcd_event_handler` (via `-Wl,--wrap=dcd_event_handler`), including TinyUSB
event-queue overflow detection. Any bus reset, unplug, unmount, or suspend
outside an idle unconfigured bus advances the connection generation and
invalidates stale traffic immediately before endpoint/controller teardown.
Controller restart disables `OTG_HS_IRQn`, tears down TinyUSB, un-gates
`PCGCCTL` and resets `USB1OTGHS` via `RCC->AHB1RSTR`, enforces a minimum 30 ms
disconnect interval, and reinitializes cleanly. The board has no VBUS sense
input. The link observes bus events and ignores DTR. M7a serves the time
protocol on the shared Link. The app mounts littlefs KV and supervises the
main, USB, Link, timer service and periodic workers with IWDG.

M7c runs the real Core, CoreLink and diag (multi_controller/D-117, multi_controller/D-118). Startup order in
`app/main.cpp`: diag, the crash counter, littlefs, the boot plan, the USB
link with its loss hook, Core (`bringUp()`, `start()`), CoreLink (which owns
the time responder), the diag Reporter, then the startup health commit. A
core that fails to start is reported and left out; USB, diag and the K1 DFU
hold keep working. The H723 registers the four mocks, `controller.cascade_pid`
and, since M10a, the pin types `actuator.pwm_dir`, `feedback.quadrature` and
`actuator.servo_pwm` (`src/core_config.cpp`). Their backends are
[`platforms/stm32/module_adapters`](../../platforms/stm32/module_adapters/README.md)
over the [TIM driver](../../platforms/stm32/tim/README.md). Since M11 it also
registers `bus.spi`, `bus.i2c`, `link.aux`, the three aux types,
`controller.aux_cascade_pid` and `imu.i2c` (16 types), on
[`platforms/stm32/bus_master`](../../platforms/stm32/bus_master/README.md) over
the [I2C](../../platforms/stm32/i2c_v2/README.md) and
[SPI](../../platforms/stm32/spi_h7/README.md) drivers. Before Core starts,
`app/main.cpp` gives the drivers the plan's timer, SPI and I2C kernel clocks,
reserves the board's timers (TIM5, the system clock) and hands the backends
the MCU pin table. The BNO055 uses the I2C master owned by its `bus.i2c`
instance. `src/bus_irqs.cpp` routes the I2C1–5 event and error lines,
SPI1–5, the DMA1 streams 0–7 and DMA2
streams 0–1, and every USART/UART (for the UART link, priority 5) to the
drivers. The drivers enable each line at priority 6 when
a unit opens (numerically at least `configMAX_SYSCALL_INTERRUPT_PRIORITY`,
5) and disable it when the unit closes; TIM5 and USB stay at 5. SPI6 (BDMA)
is refused, and the WeAct board file reserves it too (multi_controller/D-164).

## Host link: USB CDC or UART

The board offers two host links (M14, multi_controller/D-169): its USB CDC (the default) and
a UART on PD8 TX / PD9 RX (USART3, AF7), for a Pi's GPIO UART. The saved
system setting `link.transport` (`uart` or `usb_cdc`) picks one at boot, with
`link.baud` (UART only) and `link.tx_pin`/`link.rx_pin`. Their defaults come
from the board file: Core builds the running system descriptor with them
(`core::systemTypeFor`), so a USB-linked H723 describes `usb_cdc` and PD8/PD9.

- **Change:** stage, SAVE and REBOOT. A change of transport runs on the
  120 s trial (the pins window). A host on the new transport must send
  LINK_CONFIRM in time, or the board reboots to its confirmed link and
  reports `core.LinkReverted` (arg0 0 when that is USB). The UART pins are
  closed to modules only while a UART link runs or is saved; a USB link
  leaves PD8/PD9 as module pins.
- **Open:** `app/main.cpp` opens the running transport. If the UART cannot
  open (no unit for the pins, a rate the kernel clock cannot make), it falls
  back to the confirmed link and then to USB (`core.LinkReverted` cause 3).
  USB CDC, its loss hook and its watchdog participant exist only while USB
  is the link.
- **UART driver:** [`platforms/stm32/usart`](../../platforms/stm32/usart/README.md),
  FIFOs and interrupts at priority 5, no DMA (multi_controller/D-172), with 4 KiB RX and TX
  rings. `src/uart_link.cpp` is the `ByteTransport` over it. It finds the
  unit and alternate function from the MCU pin table, so any USART pin pair
  the board accepts works. Overruns, ring overflows and line errors count
  in the runtime statistics; the shared scanner keeps the bytes it has.
- **K1 recovery (multi_controller/D-170):** K1 pressed at reset and released within 1.5 s
  starts a factory-link trial: USB CDC runs for 120 s whatever is saved, and
  the LED shows `LinkRecovery`. LINK_CONFIRM on USB makes USB the confirmed
  link. Without it the board reboots to its confirmed link. Nothing else is
  written, except that a saved link change not tried yet is dropped. Held 1.5 to 2 s it shows `DfuArming`; at 2 s it requests ROM DFU
  as before. ROM DFU cannot clear the link record (it is on the external
  NOR), so this gesture is how a UART-linked board with no UART host gets
  USB back.
- **Trial guard:** if a trial is still running 10 s after its window, the
  supervision loop reboots (`core::linkTrialAbandoned`, shared with the
  S3).

A USB loss (bus reset, suspend, unplug, unmount, event-queue overflow)
closes the connection first and then disarms from the loss hook (multi_controller/D-114).
Each loss that disarmed an armed core reports one `core.UsbLinkLost`.
REBOOT_TO_LOADER reboots through the handoff's DFU request into ROM DFU;
`tools/bench_fw.py h723 --via-port COMx` uses it. The `crash` bench image
(`DRIVELINK_H723_BENCH_STARTUP=crash`) adds BenchCrash and BenchStall.

The app descriptor in the first 4 KB of the app (`src/app_descriptor.cpp`)
is stamped after the link with the ELF's SHA-256 and build id
(`tools/stamp_h723_descriptor.py`), before the build-mode record hashes the
image. The app publishes that SHA to the handoff at boot, so a crash record
names the image that crashed (multi_controller/D-116), and `tools/jtag.py decode` finds its
ELF.

To move a board from app descriptor format 1 to format 2, enter USB ROM DFU
and run `python tools/bench_fw.py h723 --erase` for a one-time flash of both
the loader and app. The format-1 loader cannot read a format-2 descriptor.
If its boot-state journal records an install, flashing only the new app
leaves the loader at `CorruptImage`. Recover with the same full ROM DFU flash.

## Build & Bench Flash

```powershell
# Validation build (configure + zero-warning Ninja build for loader & app)
python tools/validate.py --only fw-h723

# Build and flash over USB ROM DFU (WeAct BOOT0 held while resetting or after K1 >= 2 s hold)
python tools/bench_fw.py h723 --start

# Update a running app over OTA (app only, normal image); falls back to DFU when OTA is unavailable
python tools/bench_fw.py h723 --app-only --via-port COM10

# Flash a running app over DFU instead: REBOOT_TO_LOADER, then the ROM DFU device whose serial matches its UID
python tools/bench_fw.py h723 --app-only --via-port COM10 --dfu

# Loader and app on a running board: always DFU
python tools/bench_fw.py h723 --via-port COM10

# Development package (loader, app, memory map, DFU and OTA instructions) in build/firmware-h723/
python tools/validate.py --only fw-h723-package

# A bench image (each in its own build directory): fault, hang, selftest,
# starve, late-start, tim5-stall or crash
python tools/bench_fw.py h723 --app-only --erase --startup-test crash

# Image B for the M9c recovery cases: the normal app with "+b" in its version
python tools/bench_fw.py h723 --app-only --erase --startup-test variant

# The fixture-driven recovery cases (WeAct NRST on Pico GP22, PE3 read on GP26)
python tools/hil.py run --board h723 --suite recovery
```

Task priorities (multi_controller/D-119, `stm32_core_os/priorities.hpp`): supervisor 31,
timer service 30, USB 26, Link RX/TX 25, loops 1..20 as their `priority`
param, `core_cfg` 4, diag 3, `h723_main` 2. `cli task-stats` prints the
platform-neutral fixed names `main` (`h723_main`), `link_rx`, `link_tx`,
`diag`, `timer` (`timer_service`), `core_cfg`, `usb_service` (`usb_cdc`),
and `watchdog`, plus `core_loop_N`; `cli heap-stats` gives the FreeRTOS
heap's free, minimum and largest block. Measured minimum free stack across
factory loops-only and the 3-mock saved layout (bytes): `main` 2,600,
`link_rx` 2,744, `link_tx` 2,600, `diag` 2,276, `timer` 2,780, `core_cfg`
4,792, `usb_service` 2,624, `watchdog` 2,704, `core_loop_0` 3,776,
`core_loop_1` 3,828.
