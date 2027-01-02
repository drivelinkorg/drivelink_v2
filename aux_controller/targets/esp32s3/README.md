# ESP32-S3 aux target

The aux controller firmware for an ESP32-S3: an ESP-IDF 5.5.2 project on the
[aux common code](../../common/README.md) (`LinkSlave`, `ChannelBank`, the `Hal`)
and the [aux runtime](../../runtime/README.md) (the link and stats tasks, the seam
`Hal`), with an SPI and an I2C slave driver, a `BoardIo` for the seam `Hal`, and
build-time board files.

- Checks: `aux-s3` builds it with zero warnings for each board file and
  [packages](../../../docs/development.md#firmware-packages) the images; `aux-native`
  tests its pure parts.
- Each image carries a DriveLink [app descriptor](../../../docs/protocol/ota.md#app-descriptor)
  (`main/app_descriptor.cpp`, stamped after the build) so that a file shows its board and bus:
  `s3aux_spi`, `s3aux_i2c` (400 kHz), `s3aux_i2c_100khz`, or `s3aux_i2c_custom` for another clock.
  The aux itself doesn't read it.
- Build and flash commands: [development guide](../../../docs/development.md). The
  bench devkit: [bench](../../../docs/bench.md).

## Source map

| Path | What |
|---|---|
| [`include/aux_s3/`](include/aux_s3) | Pure headers, built natively too: `S3Board` (a board file's type). The identity helpers, the control timer, the exchange-start estimates and the HAL value conversions are shared in `aux_common` |
| [`boards/`](boards) | Board files (pure): `devkit.hpp` with `devkitSpi()` and `devkitI2c()` |
| [`main/`](main) | The IDF side: `app_main.cpp` (wires the runtime), `s3_board_io` (the driver enable, straps, pin release and refused-open log), `spi_slave` and `i2c_slave` (the runtime `Transport`s) |
| `sdkconfig.defaults`, `sdkconfig.board_i2c`, `sdkconfig.i2c_100khz` | The configuration; the I2C fragment picks the I2C board, and the 100 kHz fragment sets the assumed master clock for a 100 kHz bus. Every build is `-Os`, as the [main S3 images](../../../firmware/targets/esp32s3/README.md#constraints) |

The project adds:

- `protocol/`, `aux_controller/common/` and `aux_controller/runtime/` (IDF
  components under ESP-IDF);
- the shared `cascade`, `pid` and `velocity_estimator` libraries;
- the module hardware seams (`module_seams`, header-only) with their IDF backends
  (`module_adapters_idf`);
- the firmware's `motor_hal`, `rotary_encoder_hal`, `servo_hal`, `os_base` and
  `rtos_util` components.

The runtime's IDF adapters (`aux_controller/runtime/idf/`) supply the wake timers,
the task watchdog, stdout for the stats lines, the spinlock and `IRAM_ATTR`.

## Board files

A board file fills an `S3Board`: the common `Board` (transport, node id and
address straps, transport and driver-enable pins, the generated hwcaps board and
electrical limits) plus the transport's own pin numbers and, for I2C, the master
clock the exchange-start estimate assumes. The Kconfig choice `AUX_S3_BOARD` picks
one at build time; the aux stores no channel configuration.

A new board file needs: a function in `boards/`, a Kconfig choice entry, a case in
`app_main.cpp`'s `board()`, an sdkconfig fragment and an `aux-s3` build of it, and
a test in `test_s3_target.cpp`.

The devkit boards (`boards/devkit.hpp`), wired like DriveLink's bench buses:

| | SPI board (default) | I2C board (`sdkconfig.board_i2c`) |
|---|---|---|
| Transport | SPI2 slave, CS 10, MOSI 11, SCLK 12, MISO 13 (its IOMUX pins), mode 0 | I2C0 slave, SDA 4, SCL 5, master clock assumed from `CONFIG_AUX_S3_I2C_CLOCK_HZ` (400 kHz by default) |
| Node id | 0 (DriveLink's first CS slot) | 0x28, plus GPIO 15 (adds 1) and GPIO 16 (adds 2) read high at boot: 0x28..0x2B |
| Driver enable | GPIO 14, high enables (needs a board pull-down) | GPIO 14 |

The main can be DriveLink's S3 devkit or the WeAct H723 (SPI2 on PB12–PB15, I2C1 on
PB8/PB9, and its PD10 on this devkit's EN; wiring in
[bench.md](../../../docs/bench.md#m11-h723-main-with-the-s3-aux)). The aux image is
the same for both.

**Channel pins.** Both boards offer the same 18: 0, 1, 2, 3, 6, 7, 8, 9, 17, 18, 21,
39, 40, 41, 42, 45, 46, 47, each for MCPWM motor PWM, LEDC servo PWM, PCNT encoder
A/B or GPIO motor DIR (the S3 routes them through its pin matrix).

- They are the module pins of DriveLink's S3 devkit
  ([its board table](../../../docs/boards/esp32s3_devkit.md)) less both buses' pins
  (so one devkit can be wired to both buses and reflashed to switch), the straps,
  the enable and the RGB LED pins 38 and 48.
- The strapping pins 0, 3, 45 and 46 are flagged unsafe at reset: CONFIGURE refuses
  outputs on them.

**Units and limits.**

| Resource | Available |
|---|---|
| Motor | 6 MCPWM operators, each motor its own timer and frequency; PWM 5..100 kHz |
| Servo | 8 LEDC channels on 4 frequencies; 50..333 Hz |
| Encoder | 4 PCNT units; glitch filter up to 12787 ns |
| Closed loop | 125..1000 Hz per channel |

Each open takes the explicit unit verified by CONFIGURE. A servo also takes the
verified LEDC timer (multi_controller/D-68).

**Drive levels** ([PIN_DRIVE](../../../docs/protocol/aux-link.md#pin_drive)) cover the
link's MISO, SDA and SCL and each channel's outputs; the driver enable keeps its
default.

## Rules

- **One context.** The link task (the runtime's `LinkRunner`, core 1, priority 20)
  makes every `LinkSlave` and `Hal` call. The slave interrupts only move bytes and
  timestamps and wake it.
- **Poll timer.** A 1 kHz `esp_timer` wakes it for `LinkSlave::poll()` (the
  watchdog and due reversals; a reversal's zero may last up to one poll period
  longer than its PWM period).
- **Driver state.** Each driver keeps its interrupt-task state under one spinlock
  (the runtime's `CriticalSection`, a `portMUX_TYPE` here): the I2C interrupt runs
  on the link task's core, the GPIO interrupts (SPI's NSS edges) on core 0, where
  `app_main` installs their service.
- **Control timer.** A one-shot `esp_timer` wakes the same link task at the earliest
  closed-loop deadline. It runs independently of the bus, with its own measured
  interval per channel. The task samples due channels after handling completed
  transfers and checking the watchdog. If programming the one-shot fails, the
  periodic poll still serves overdue channels and the task tries programming the
  next deadline again.
- **Outputs off until commanded.**
  - At boot every channel pin is as at reset and `S3BoardIo::init` drives the driver
    enable low. Until then (the ROM, the bootloader, early `app_main`) the enable pin
    floats, so the board needs a pull-down on it, as on every aux output.
  - A board check error, a failed transport start or a failed board I/O init leaves
    the link stopped.
  - A channel opens forced low, written zero and released. Closing it forces it low
    and puts every pin back to input with a weak pull-down (the seam `Hal`'s rule,
    aux_controller/D-11).
- **A hung link task.** The link's own watchdog is polled by the link task, so it
  can't trip while that task hangs. The task is on the task watchdog with a 1 s
  timeout (`CONFIG_ESP_TASK_WDT_TIMEOUT_S`, the minimum) and
  `CONFIG_ESP_TASK_WDT_PANIC`: a hang resets the aux within about 1 s, the longest
  timeout CONFIGURE allows, and every output goes back to its reset state.
- **Logging.** After the boot lines `app_main` sets every log tag to WARN: the
  firmware HALs log each channel open and close at INFO, and on the UART console a
  line costs ~10 ms of the link task at START, past the watchdog's timeout. Only a
  refused open (a warning) still logs there.
- **Allocation.** Setup allocates (the slave, the DMA buffers). Channel opens and
  closes create and free the seam backends' objects, at START and when a
  configuration is dropped only (the `Hal` rule). Nothing allocates, blocks or logs
  per exchange or in an interrupt; interrupt code is in IRAM.

## Identity

HELLO reports the app version (the root `VERSION`), the first four bytes of the ELF
SHA-256 as the build id, the factory MAC as the unique id, and a session id from the
hardware RNG that is never 0 and never the last boot's (kept in RTC memory across a
reset).

Frame limits: the link's ceilings on SPI (157-byte command, 241-byte state). I2C
advertises 157/160 bytes to keep either direction, including any 32-byte mailbox,
within its 192-byte buffers.

## SPI slave

ESP-IDF's `spi_slave` on SPI2 with DMA.

- One transaction is queued at a time: the prepared reply, zero-filled to
  `PreparedReply::rx_capacity`, with the same RX capacity, so neither a packed
  transfer the aux didn't expect nor the longer layout after START is cut short.
- The exchange start is the NSS falling edge: a GPIO interrupt logs edges in a ring
  and the transfer takes the latest one at or before its end (an exchange clocked
  while no reply was queued leaves an edge but no transfer).
- After a transfer the link task hands the bytes to `LinkSlave::onTransfer` and
  queues the next reply.

Limits:

- The master must not clock the next exchange before the reply is queued (the
  transfer's processing plus the slave's ~18 µs reload after CS rises). An exchange
  that finds none reads zeros and is a lost cycle.
- A reply `poll()` rebuilds between exchanges (the watchdog latch) can't replace the
  queued one, so the latch shows one exchange later (`stale_reply`).

## I2C slave

A register-level slave on the I2C controller, because the IDF slave driver can't
recover from a partial read on the S3: its TX path stays one byte behind until the
peripheral is reset. Every I2C aux must start each reply at its first byte
(aux_controller/D-18).

Its own IRAM interrupt takes the request from the RX FIFO and, at the read-address
match, tops up the preloaded reply and releases SCL. The link task hands the request
to `LinkSlave` and, at the STOP, resets the controller and preloads the next reply.

- A STOP resets the controller only if the transfer touched it (addressed, a byte
  gone from the preloaded TX FIFO, or a reload that met a busy bus); other STOPs on
  a shared bus are counted and ignored.
- Past the reply the master reads zeros (up to 192 bytes), never a stretched SCL.
  `leftover` counts reloads whose reply the master didn't read whole (a partial
  read, or an exchange aborted before the read).
- The exchange start is the first request byte (the RX FIFO watermark at one byte)
  minus two byte times when the read-address match follows it by the request's byte
  times ±25 %; otherwise the match minus the whole request's bit time
  (`start_fallback`).
- The reload waits for the bus to go idle without blocking the link task. A bus
  still busy after 20 ms, or a request without a STOP for 20 ms, resets the
  controller anyway, which lets go of SDA and SCL; the next STOP reloads again.

**Assumed clock.** Bit times use `CONFIG_AUX_S3_I2C_CLOCK_HZ` (100..400 kHz, default
400 kHz, multi_controller/D-167), so it must match DriveLink's `bus.i2c` `clock_hz`.
For a 100 kHz bus, add `sdkconfig.i2c_100khz` after `sdkconfig.board_i2c`:

```powershell
idf.py -B build/i2c_100khz -D SDKCONFIG=build/i2c_100khz/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz" build
```

## Console and JTAG

UART0 (the devkit's USB-UART bridge) at 115200. Built-in USB-Serial-JTAG stays
powered on boot (`esp_driver_usb_serial_jtag` in `COMPONENTS` and
`CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y`, matching the main S3 image) so
`tools/jtag.py` works on unmodified normal images without enabling a secondary
console. The boot log names the board, the
transport and its pins, the node id and strap levels, the session id and the version.
With `CONFIG_AUX_S3_STATS_LOG` a task prints every `CONFIG_AUX_S3_STATS_PERIOD_MS`
(5 s):

- `aux link:` the eight wire counters, the local slave stats, the active and wire
  epochs, a pending START switch, the watchdog latch, the link task's wakes and its
  longest service in the last second.
- `aux driver:` the driver's counters, the HAL's write errors and refused opens, and
  both tasks' free stack.
  - SPI: `transfers`, `nss_falls`, `no_edge`, `queue_err`, `stale_reply`.
  - I2C: `exchanges`, `empty_req`, `start_fallback`, `reloads`, `timeout_reloads`,
    `busy_timeouts`, `leftover`, `write_only`, `other_stops`, `touched_stops`,
    `tx_empty`, `rx_overflow`.
- `aux control:` completed and missed control ticks across the channels and maximum
  deadline lateness in µs for the current configuration. `timer_errors` counts wake
  timer errors since the task started. The independent poll wake retries failed timer
  start or stop operations.
