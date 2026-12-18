# Phase 9b — Shared aux runtime and the seam Hal

Moves the S3 aux's target-independent parts into code every aux target
shares: the pure helpers into `aux_controller/common/`, the link task,
transport seam and stats into a new `aux_controller/runtime/`, and an
`aux_common::Hal` built on DriveLink's own motor and servo hardware seams
(`mod_motor::hw`, `mod_servo::hw`) in place of the S3-only `S3Hal`. The S3
aux moves onto them with no change in behaviour; the F411 uses them in
Phase 9c. Design: [design.md](design.md) §7. Decisions: D-6 to D-9 in
[decisions.md](decisions.md). Agreed with the user on 2026-12-18.

## Starting

- The plan commit that opened this phase is on both `aux_controller-phase-9a`
  and `aux_controller-phase-9b` (D-8). The draft PR into `main` holds the
  steps; resume from its first unticked step.
- **9a runs at the same time** on `aux_controller-phase-9a`. This phase
  owns `aux_controller/common/`, `aux_controller/runtime/`,
  `aux_controller/targets/esp32s3/`, `aux_controller/test/`,
  `firmware/platforms/esp_idf/` and the seam headers in
  `firmware/components/mod_motor/` and `mod_servo/` if they need to move.
  Don't touch `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`,
  `vendor/`, `tools/bench_fw.py` or `aux_controller/targets/stm32f411/`.
  Expect small conflicts with 9a only in `docs/bench.md`,
  `docs/development.md` and `tools/validation/`; whichever PR merges
  second takes `main` in with a merge.
- The runtime must also serve the F411 (FreeRTOS on the shared STM32
  `core_os`, Phase 9c), but this phase builds and tests it only for the S3
  and natively. Keep every IDF-specific call behind the small adapters of
  step 2 so 9c adds an STM32 adapter and nothing else.
- Read: [workflow.md](workflow.md), [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md),
  the [common README](../../aux_controller/common/README.md), the
  [S3 target README](../../aux_controller/targets/esp32s3/README.md) and
  its sources, the [test support README](../../aux_controller/test/support/README.md),
  `firmware/components/mod_motor/include/mod_motor/hardware.hpp`,
  `firmware/components/mod_servo/include/mod_servo/hardware.hpp`,
  `firmware/platforms/esp_idf/module_adapters_idf/`, the
  [rtos_util README](../../firmware/components/rtos_util/README.md),
  `host/test/aux_hil_bench.py` (how it reads the aux console),
  `docs/bench.md` (Auxiliary controller Phase 7 and 8c, M11), and the
  `CLAUDE.md` files on the path of every file you edit.

## Part 1 — code

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Moves are `git mv` plus edits.

1. **Pure helpers into `aux_controller/common/`.** From
   `targets/esp32s3/include/aux_s3/`: the version parse and session-id rule
   (`identity.hpp`), `ControlSchedule` (`control_timer.hpp`), the
   exchange-start estimators (`exchange_start.hpp`: the NSS edge ring and
   the I2C start estimate from bit times) and the HAL value conversions
   (`hal_math.hpp`), renamed into `drivelink::aux_common` where they are
   transport- or MCU-neutral. They keep the common rules (pure C++20, no
   allocation, bounded). Tests: their existing native tests move with them
   into `aux_controller/test/native/` (aux-native) and still pass.
2. **`aux_controller/runtime/`** (CMake target `drivelink_aux_runtime`,
   namespace `drivelink::aux_runtime`; an IDF component under ESP-IDF, a
   plain CMake library elsewhere). Target-shared but not pure: FreeRTOS,
   `rtos_util`, `core_os::nowUs()`.
   - `Transport` and `Wake` from `targets/esp32s3/main/transport.hpp`,
     without `esp_err_t` (a `core_os::Err` or `bool`).
   - `LinkRunner` from `link_runner.{hpp,cpp}`: the link task (transport
     service, `LinkSlave::poll()`, the control schedule, the snapshot),
     with the same priorities and timing, configured by a struct instead of
     Kconfig macros.
   - The stats from `stats.{hpp,cpp}`: a formatter writing exactly today's
     `aux link:`, `aux driver:` and `aux control:` lines (fields, order and
     spelling; `host/test/aux_hil_bench.py` parses them) to a line sink, and
     the stats task.
   - Small per-platform adapters, each one interface in `runtime/` and one
     implementation per platform: the wake timer (periodic and one-shot;
     the S3's `TaskTimer` returns `esp_err_t`, the STM32 one
     `core_os::Err`), the task watchdog (S3: `esp_task_wdt`; STM32 in 9c:
     the IWDG), the line sink (S3: stdout), and the interrupt-code
     attribute (`IRAM_ATTR` on the S3, empty elsewhere). The S3 adapters
     live in the S3 target or under `runtime/`'s IDF folder.
   - README (what it holds, the one-context rule, the adapters, how a
     target wires it), and `aux_controller/CLAUDE.md` gains the `runtime/`
     rules (real-time rules as the S3 target's: no heap, logging or
     blocking per exchange or in interrupts).
   - Tests: native tests of the stats formatter (golden lines from a
     snapshot) and of `LinkRunner`'s scheduling with the native
     `rtos_util` backend and a fake transport and timer, if `rtos_util`'s
     native backend supports it; otherwise the scheduling logic is split
     into a pure part and tested there.
3. **Seam Hal.** A `SeamHal` (name it to fit) implementing
   `aux_common::Hal` over `mod_motor::hw::openPwmDir`,
   `openQuadrature` and `mod_servo::hw::openServoPwm`, plus a small
   target `BoardIo` interface for the driver enable and the straps. It
   follows the Hal contract in the common README: opens leave outputs off
   and may allocate (START and dropped configurations only); writes, reads,
   enable and straps never block or allocate; `motorWrite` writes DIR only
   with a nonzero magnitude; closes put pins back to their reset state. A
   motor forced off uses the seam's `forceLow()` (interrupt-masked on
   STM32, D-67), and `releaseForce()` before the next nonzero write. Servo
   pulses convert to the backend's `resolutionBits()` at its frequency.
   Its error counters match today's `S3Hal` (write errors, refused opens).
   `module_adapters_idf` must build for the aux without DriveLink's core:
   trim its component requirements to the seam headers and `core_os`
   types (move the seam headers into a small header-only component if the
   module components can't be required without `core`). Tests: native
   tests against fake seam backends (reuse the firmware's
   `fake_motor_hw`/`fake_servo_hw` where they fit): open/close per class,
   magnitude and sign to duty, DIR only on nonzero, the force on close and
   on a zero after a trip, servo µs to ticks at 14 and 16 bits, a refused
   open giving the channel's fault, an encoder sample failure reaching the
   bank's feedback fault path, the enable and straps through a fake
   `BoardIo`.
4. **S3 aux onto the runtime.** `spi_slave` and `i2c_slave` implement the
   runtime `Transport`; `app_main.cpp` builds the board, `SeamHal` with the
   S3 `BoardIo`, `LinkSlave`, the runner and the stats on the runtime; the
   project's components add `runtime`, `module_adapters_idf` and the seam
   headers. `s3_hal.{hpp,cpp}`, `link_runner.{hpp,cpp}`,
   `stats.{hpp,cpp}` and `transport.hpp` go. Kconfig options, sdkconfig
   fragments, board files, boot lines and stats lines stay the same. The
   S3 README describes the new layout; design §7 already names
   `runtime/` (plan commit). Tests: `aux-s3` builds every board with zero
   warnings; `test_s3_target.cpp` still covers the board files.

## Gate

- The affected set: `aux-native`, `aux-s3`, `native`, and `fw-s3` (or
  `fw-s3-hil-app`) if `module_adapters_idf` or the seam headers change. No
  `ci:full`.
- `dup` passes; update the baseline for removed groups as the
  [code_duplication workflow](../code_duplication/workflow.md) says.
- Before pushing: `python tools/validate.py affected`.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

The WeAct H723 is the main with its M11 aux harness and the S3 aux devkit
on COM5 ([M11 procedure](../../docs/bench.md#m11-h723-main-with-the-s3-aux)).
Unloaded board, motor and driver supply off, shared lock held; ask before
each run that drives pins and before each flash.

- **B0. S3 aux regression, raw I/O:** flash the three aux images (SPI, I2C,
  I2C 100 kHz) built from this branch; run the M11 `bare` case, then
  `steady` on SPI 10 MHz / 1 kHz, I2C 400 kHz / 100 Hz and I2C 100 kHz /
  50 Hz, and `reset`, `watchdog` and `link-loss` on SPI and I2C. The
  console's stats lines parse as before; more than 1 KiB free on every aux
  task stack.
- **B1. S3 aux regression, closed loop (disarmed, unloaded):** the
  [Phase 8c disarmed checks](../hardware-checklist.md#closed-loop-disarmed-follow-up-phase-8c)
  on the S3 aux, since the motor and encoder now go through the seams.
- One short row per run in the [hardware log](../hardware-log.md); the
  numbers in the PR; restore the S3 aux to its production image and the
  [board state](../hardware-checklist.md#board-state).

## Exit criteria

- The S3 aux runs on `aux_controller/runtime/` and the seam Hal; its own
  `s3_hal`, `link_runner` and `stats` are gone.
- B0 and B1 pass with no regression against the Phase 7/8c and M11
  results.
- The runtime's platform parts are behind adapters, so 9c adds the STM32
  ones without changing the runtime.

## Size and ratings

About 2000 changed lines (moves included). D 6, I 7.
