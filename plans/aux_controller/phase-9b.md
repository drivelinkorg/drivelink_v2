# Phase 9b — Shared aux runtime and the seam Hal

Moves the S3 aux's target-independent parts into code every aux target
shares: the pure helpers into `aux_controller/common/`, the link task,
transport seam and stats into a new `aux_controller/runtime/`, and an
`aux_common::Hal` built on DriveLink's own motor and servo hardware seams
(`mod_motor::hw`, `mod_servo::hw`) in place of the S3-only `S3Hal`. The S3
aux moves onto them with no change in behaviour; the F411 uses them in
Phase 9c. The bench script also learns to run the closed-loop and motor
cases with the H723 main, so 9b, 9c and 9d share one setup. Design:
[design.md](design.md) §7. Decisions: D-6 to D-11 in
[decisions.md](decisions.md). Agreed with the user on 2026-12-18; review
fixes agreed the same day.

## Starting

- The plan commits that opened this phase are on both
  `aux_controller-phase-9a` and `aux_controller-phase-9b` (D-8). The draft
  PR into `main` holds the steps; resume from its first unticked step.
- **9a runs at the same time** on `aux_controller-phase-9a`. This phase
  owns `aux_controller/common/`, `aux_controller/runtime/`,
  `aux_controller/targets/esp32s3/`, `aux_controller/test/support/`,
  `firmware/platforms/esp_idf/`, `host/test/aux_hil_bench.py` and the
  aux roles in `docs/bench.example.toml`. Don't touch
  `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`, `vendor/`,
  `tools/bench_fw.py`, `host/test/bench/inventory.py` or
  `aux_controller/targets/stm32f411/`. Leave the seam headers where they
  are (`firmware/components/mod_motor/include/`, `mod_servo/include/`):
  the H723 build and the STM32 `module_adapters` include them from there.
- **Files both phases edit:** `aux_controller/CLAUDE.md` (9b adds the
  `runtime/` rules, 9a the F411 target line),
  `aux_controller/test/native/CMakeLists.txt` (9b moves tests, 9a adds the
  F411 pure test), `tools/dup/baseline.yaml`, `tools/validation/checks.py`,
  `docs/bench.md`, `docs/development.md`. Keep each edit small and local.
  Whichever PR merges second takes `main` in with a merge; for
  `baseline.yaml`, take either side and rerun `python tools/dup.py update`
  rather than hand-merging.
- The runtime must also serve the F411 (FreeRTOS on the shared STM32
  `core_os`, Phase 9c), but this phase builds and tests it only for the S3
  and natively. Keep every IDF-specific call behind the adapters of step 2
  so 9c adds STM32 adapters and nothing else.
- Read: [workflow.md](workflow.md), [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md),
  the [common README](../../aux_controller/common/README.md) (its safety
  rules), the [S3 target README](../../aux_controller/targets/esp32s3/README.md)
  and its sources, the [test support README](../../aux_controller/test/support/README.md),
  `firmware/components/mod_motor/include/mod_motor/hardware.hpp`,
  `firmware/components/mod_servo/include/mod_servo/hardware.hpp`,
  `firmware/platforms/esp_idf/module_adapters_idf/`, the
  [rtos_util README](../../firmware/components/rtos_util/README.md),
  `host/test/aux_hil_bench.py`, `docs/bench.md` (Auxiliary controller
  Phase 7 and 8c, M11), the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md)
  (step 5), the [code_duplication workflow](../code_duplication/workflow.md),
  and the `CLAUDE.md` files on the path of every file you edit.

## Part 1 — code

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Moves are `git mv` plus edits.

1. **Pure helpers into `aux_controller/common/`.** From
   `targets/esp32s3/include/aux_s3/`: the version parse and session-id rule
   (`identity.hpp`), `ControlTimer` (`control_timer.hpp`), the
   exchange-start estimators (`exchange_start.hpp`: the NSS edge ring and
   the I2C start estimate from bit times) and the HAL value conversions
   (`hal_math.hpp`), in `drivelink::aux_common` where they are transport-
   or MCU-neutral. They keep the common rules (pure C++20, no allocation,
   bounded). Tests: their cases in `aux_controller/test/native/`'s
   `test_s3_target.cpp` split out into test files of their own for the
   moved headers and still pass; the board-file cases stay.
2. **`aux_controller/runtime/`** (CMake target `drivelink_aux_runtime`,
   namespace `drivelink::aux_runtime`; an IDF component under ESP-IDF, a
   plain CMake library elsewhere). Target-shared but not pure: FreeRTOS,
   `rtos_util`, `core_os::nowUs()`.
   - `Transport` and `Wake` from `targets/esp32s3/main/transport.hpp`,
     without `esp_err_t` (a `core_os::Err` or `bool`).
   - `LinkRunner` from `link_runner.{hpp,cpp}`: the link task (transport
     service, `LinkSlave::poll()`, the control schedule, the snapshot),
     with the same priorities and timing, configured by a struct instead of
     Kconfig macros (stack, priority, poll rate, and an optional core id
     that only the S3 uses). Its scheduling decisions (the control
     deadline, the snapshot period, the service-time maximum) move into a
     pure part.
   - The stats from `stats.{hpp,cpp}`: a formatter writing exactly today's
     `aux link:`, `aux driver:` and `aux control:` lines (fields, order and
     spelling; `host/test/aux_hil_bench.py` parses them) to a line sink, and
     the stats task.
   - Per-platform adapters, each one interface in `runtime/` and one
     implementation per platform: the wake timer (periodic and one-shot;
     the S3's `TaskTimer` returns `esp_err_t`, the STM32 one
     `core_os::Err`), the critical section that guards the snapshot and the
     drivers' interrupt-shared state (today `portMUX_TYPE` with
     `portENTER_CRITICAL(&lock)`, IDF only; STM32 FreeRTOS takes no
     argument), the task watchdog (S3: `esp_task_wdt`; STM32 in 9c: the
     IWDG), the line sink (S3: stdout), and the interrupt-code attribute
     (`IRAM_ATTR` on the S3, empty elsewhere). The S3 adapters live in the
     S3 target or under `runtime/`'s IDF folder.
   - README (what it holds, the one-context rule, the adapters, how a
     target wires it), and `aux_controller/CLAUDE.md` gains the `runtime/`
     rules (the real-time rules of the S3 target: no heap, logging or
     blocking per exchange or in interrupts).
   - Tests: native tests of the stats formatter (golden lines from a
     snapshot) and of the runner's pure scheduling part (the native
     `rtos_util` backend has no `TaskTimer`, so the task itself is tested
     on the bench).
3. **Seam Hal.** A `SeamHal` (name it to fit) implementing
   `aux_common::Hal` over `mod_motor::hw::openPwmDir`,
   `openQuadrature` and `mod_servo::hw::openServoPwm`, plus a target
   `BoardIo` interface: the driver enable, the straps, and
   `releasePin(pin)` (S3: `gpio_reset_pin` plus the weak pull-down, as
   `S3Hal` does; STM32 in 9c: analog). It keeps today's `S3Hal` behaviour
   exactly (D-11, a safety rule):
   - **Open** = the seam open (created forced low) + `write(0)` +
     `releaseForce()`: the output is off and stays off until a nonzero
     command. A refused open releases every pin of the channel through
     `releasePin` and gives the channel its fault bit.
   - **Close** = `forceLow()` + destroy the seam object + `releasePin` on
     every pin of the channel (PWM, DIR, A, B, servo), so every pin is
     back to its reset state with a pull-down; the seams alone leave DIR
     driven and the PWM pin floating.
   - **Writes**: `motorWrite` writes DIR only with a nonzero magnitude
     (the seam already does); a zero is a zero duty, not a force; the
     watchdog trip, force bits and reversal stay in `ChannelBank`, which
     already writes zero. Servo pulses convert to the backend's
     `resolutionBits()` at its frequency.
   - **Encoders**: the sample count and failure path as today (a failed
     read reaches the bank's feedback fault path).
   - **Allocation** only at opens and closes (START and dropped
     configurations), per the common README.
   - The error counters match today's `S3Hal` (write errors, refused
     opens).
   - `module_adapters_idf` must build for the aux without DriveLink's core:
     its component `mod_motor` REQUIRES `core`, so add a header-only IDF
     component (for example `motor_servo_seams`) whose INCLUDE_DIRS point
     at the existing `mod_motor/include`, `mod_servo/include` and
     `core_os/include` directories, and have `module_adapters_idf` (and the
     aux) require it instead of the module components where it only needs
     the seams. The DriveLink S3 firmware build is unchanged.
   - Tests: native tests against fake seam backends (reuse the firmware's
     `firmware/test/native/tests/fake_motor_hw.hpp` and
     `fake_servo_hw.hpp` where they fit, otherwise fakes in
     `aux_controller/test/support/`) and a fake `BoardIo`: each open is
     forced, written 0 and released; each close forces, destroys and
     releases every pin; a refused open releases its pins and sets the
     fault; magnitude and sign to duty; DIR only on nonzero; servo µs to
     ticks at 14 and 16 bits; an encoder sample failure; the enable and
     straps.
4. **S3 aux onto the runtime.** `spi_slave` and `i2c_slave` implement the
   runtime `Transport`; `app_main.cpp` builds the board, `SeamHal` with the
   S3 `BoardIo`, `LinkSlave`, the runner and the stats on the runtime; the
   project's components add `runtime`, `module_adapters_idf` and the seam
   component. `s3_hal.{hpp,cpp}`, `link_runner.{hpp,cpp}`,
   `stats.{hpp,cpp}` and `transport.hpp` go. Kconfig options, sdkconfig
   fragments, board files, boot lines and stats lines stay the same. The
   S3 README describes the new layout. Tests: `aux-s3` builds every board
   with zero warnings; the board-file tests still pass.
5. **Check inputs.** Use the drivelink-tooling skill. `aux-s3`'s inputs in
   `tools/validation/checks.py` gain `aux_controller/runtime`,
   `firmware/platforms/esp_idf/module_adapters_idf`, the seam component,
   the seam headers and `core_os/include/core_os/types.hpp`; `aux-native`'s
   gain `aux_controller/runtime` for its pure parts. Run `python
   tools/validate.py --only dup` and accept or remove what it reports
   (`existing` can't be used for new copies). Tests: the validation tool's
   tests.
6. **H723 closed-loop and motor cases in `aux_hil_bench.py`** (D-10). With
   `--main h723`, `closed-loop` and `motor` run like on the S3 main (the
   Phase 8c disarmed procedure: gain acknowledgement, the 500 Hz → 1 kHz
   rate and basic → full telemetry changes, 10,000 clean exchanges at zero
   duty, stack marks from `cli task-stats`, the layout restored). The
   aux's motor PWM, DIR and encoder A/B pins become harness roles in the
   H723's `bench.local.toml` aux block (the commented example in
   `docs/bench.example.toml`), refused until declared, like the bus roles.
   Docs: the M11 section of `docs/bench.md` (the new roles, wiring table
   rows, the cases). Tests: the script's unit tests (case selection,
   refused roles, the report fields) in its existing test module.

## Gate

The affected set (no `ci:full`): it selects `aux-native`, `aux-s3`,
`fw-h723` (through `aux_controller/common`) and, for
`module_adapters_idf`, the S3 firmware checks.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

The WeAct H723 is the main with its M11 aux harness and the S3 aux devkit
on COM5 ([M11 procedure](../../docs/bench.md#m11-h723-main-with-the-s3-aux)).
Unloaded board, motor and driver supply off, shared lock held; ask before
each run that drives pins, before wiring the new motor/encoder roles, and
before each flash.

- **B0. S3 aux regression, raw I/O:** flash the three aux images (SPI, I2C,
  I2C 100 kHz) built from this branch; run the M11 `bare` case, then
  `steady` on SPI 10 MHz / 1 kHz, I2C 400 kHz / 100 Hz and I2C 100 kHz /
  50 Hz, and `reset`, `watchdog` and `link-loss` on SPI and I2C. The
  console's stats lines parse as before; more than 1 KiB free on every aux
  task stack.
- **B1. S3 aux regression, motor and closed loop (disarmed, unloaded):**
  wire the aux motor/encoder roles (with approval), then the `motor` case
  and the `closed-loop` case on SPI (10 MHz / 1 kHz) and I2C (100 kHz /
  50 Hz, the matched image) with `--main h723`, at `--stack-bytes 4096`
  and `3072`, against the
  [Phase 8c disarmed criteria](../hardware-checklist.md#closed-loop-disarmed-follow-up-phase-8c).
  Check with a meter or the inventory's unconnected pins that every closed
  channel's pins read low (pull-down) after the run.
- **HIL selector:** `python tools/hil.py affected origin/main` for this
  branch; run what it selects for the main S3 that the bench can run, and
  record the rest as deferred with its checklist entry (the aux-pair
  suites wait for HIL Phase E).
- One short row per run in the [hardware log](../hardware-log.md); the
  numbers in the PR; restore the S3 aux to its production image and the
  [board state](../hardware-checklist.md#board-state), and leave the new
  roles declared.

## Exit criteria

- The S3 aux runs on `aux_controller/runtime/` and the seam Hal; its own
  `s3_hal`, `link_runner` and `stats` are gone.
- The seam Hal keeps today's open, close, pin-release and write behaviour,
  with native tests for each part.
- B0 and B1 pass with no regression against the Phase 7/8c and M11
  results, and `closed-loop`/`motor` run with the H723 main.
- The runtime's platform parts are behind adapters, so 9c adds the STM32
  ones without changing the runtime.

## Size and ratings

About 2300 changed lines (moves included). D 6, I 7.
