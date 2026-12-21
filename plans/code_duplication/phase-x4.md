# X4 — Board seams

Agreed on 2026-12-20. The [roadmap](roadmap.md#x4--board-seams) defines the
area and ownership. Progress, validation and handoff are in the draft PR.

X4 covers `firmware/components/core_os/`, `firmware/platforms/esp_idf/`,
`firmware/targets/esp32s3/` and `aux_controller/` outside its tests, with
aux 9c's changes included (D-45). It shares the board-seam scaffolding that
the native, ESP-IDF and STM32 backends and the two main targets repeat. The
live paths stay as they are: real-time loops, watchdogs, safety rules, wire
bytes, diagnostic codes and arguments, timing and board memory (D-17).

## Base and branch (D-45)

- The branch starts at aux 9c's head (`aux_controller-phase-9c`, #331,
  `d9a7fd73`). #331's code is done and only its bench runs are left.
  `origin/main` is merged in at `bb09ea30`, which brings imu_i2c I2 (#330).
- The draft PR targets `aux_controller-phase-9c`, so its diff shows X4. It
  also shows #330's merge until 9c takes `main`.
- Once #331 merges, the implementation session merges `origin/main` into the
  branch, retargets the PR to `main`, and runs `python tools/dup.py gate`
  again.
- If #331 gets more commits first (its Part 2 fixes), merge
  `origin/aux_controller-phase-9c` into the branch before the step that
  touches those files.
- Never rebase the branch.

## Inventory

On the merged base `bb09ea30`, `python tools/dup.py gate` finds 1,090
known groups. X4 owns 61 of them: 49 `existing`, 7 `coincidental`, and 5
`independent-implementation` that 9c added. X4 also clears two more
`existing` groups:
- the STM32-only `motor_hw_stm32.cpp` ~ `servo_hw_stm32.cpp` group (90
  tokens), moved from X5 (D-46);
- the `tools/bench_fw.py` group at 350–360 ~ 474–484, given to X4 by D-44.
  The second D-44 group is gone since aux 9a.

That makes **51 `existing` groups** to remove or categorize.

The latest deep run on `main` ([run 50603675246](https://github.com/drivelinkorg/drivelink_v2/actions/runs/50603675246),
`15eb471d`) gives X4 16 reported groups scoring 5 or more. X4 also takes the
reset-line semantic group (score 9, D-37). The top of the list:

| Score | Group |
|---:|---|
| 10 | servo output seam: `servo_hw_idf.cpp`, `servo_hw_stm32.cpp`, the native fakes and `servo_hw_sim.cpp` |
| 9 | `PeriodicTask` start and tick loop: native, `periodic_task_idf.cpp`, `periodic_task_stm32.cpp` |
| 9 | `setPeriod` across native, ESP-IDF and STM32 `PeriodicTask` and `TaskTimer` |
| 9 | reset line: `reset_line_native.cpp`, `reset_line_idf.cpp`, `reset_line_stm32.cpp` (D-37) |
| 7 | motor PWM/DIR and quadrature writes: `motor_hw_idf.cpp`, `motor_hw_stm32.cpp`, the fakes |
| 7 | UART transport RX hand-off: `uart_transport.cpp` ~ H723 `uart_link.cpp` |
| 6 | KV store open and read: native, ESP-IDF and STM32 `kv_store_*.cpp` (two groups) |
| 6 | app descriptor drift (0.82): the S3 and H723 `app_descriptor.cpp` |
| 5 | F411 `device_identity.cpp` ~ H723 `device_identity.cpp`; native ~ ESP-IDF KV writes (two groups); I2C transfer (`bus_master_idf` ~ STM32 `bus_master`); periodic task accessors; `rtos_sync` ~ `rtos_native`; `stoppable_task` ~ `rtos_native` |

Difficulty 7, importance 8. Planned as one PR, estimated at 1,500–3,000
changed lines of source, tests and docs. After step 1, re-estimate. If the
estimate goes over about 4,000 lines, stop and propose sub-phases.

## Shared code (D-47, D-48)

Each helper goes in the narrowest home all its callers share. No copy moves
into an X2 or X3 area. These are new helpers there, and wire bytes and
diagnostic codes don't change.

| Shared part | Home |
|---|---|
| App descriptor placeholder (magic, format, MCU, board, hash, version, image name) | a `constexpr` builder in `protocol/include/drivelink/protocol/app_descriptor.hpp` |
| `startCore` type-table check and bring-up stages; the `diag::ReporterConfig` fill from a core | `firmware/components/core` |
| The two targets' `kModuleTypes` list (#330 has merged) | A header both targets include. `core` can't depend on the modules, so this is a small header-only component with a README. If the build graph refuses it, the group gets `coincidental` and the PR says why |
| Fixed-task stack stats, diag-sink forwarding, `PeriodicTask` ctor/dtor, argument checks and accessors (ESP-IDF and STM32) | `firmware/components/core_os/backend/freertos/` |
| The pool mutex of `mcpwm_pool`, `ledc_pool` and `pcnt_pool` | `rtos_util` |
| `make_unique`, `open()` or `initError()`, then `nullptr` on error | the module seam headers (`mod_motor`, `mod_servo`, `mod_aux_link` hardware seams) |

`PeriodicTask` keeps one tick loop per backend: the native thread, the
ESP-IDF Task WDT and bench-crash placement, the STM32 watchdog and timer
service. Those groups get `per-mcu-hot-path`, with the reasoning as their
measurement (D-47).

## Part 1 (cloud)

0. **Plan.** This file, the roadmap, status, decisions and design, and the
   draft PR. Done in the plan commit.
1. **Inventory and baseline sizes.**
   - Dispatch `dup.yml` (deep) on the branch to get scores for 9c's new
     code. If it can't run, use `python tools/dup.py nightly` locally and
     say so in the PR.
   - Record the owned groups in the PR and recheck the 51 `existing`.
   - Set up the toolchains (`sudo sh tools/setup_linux.sh arm` and ESP-IDF
     v5.5.2, see `docs/setup.md`). Build:
     - the ESP32-S3 `r8-xip` and generic images;
     - the H723 loader and app;
     - the S3 aux SPI and I2C images;
     - the F411 aux image.
   - Record text, data, BSS and image sizes for later comparison.
2. **Protocol and core helpers.**
   - Add the descriptor builder. Move both targets onto it.
   - Add a native test in `protocol/test/` that compares the builder's
     bytes with a hand-written expected array for each board.
   - Share the `startCore` check and the reporter-config fill between
     `esp32s3/main/main.cpp` and `stm32h723/app/main.cpp`. Keep each
     target's error values, stages and indices (`kInitFailed` arguments).
   - Share the module-type list.
   - Native tests: the stage and index of each failure, and the list's
     contents and order.
3. **core_os.**
   - Share the FreeRTOS pieces listed above.
   - Reduce the repeats among `one_shot.hpp`, `periodic_timer.hpp` and
     `periodic_task.hpp`; between `rtos_sync.cpp` and `rtos_native.cpp`;
     inside `sync.cpp`; and inside `lfs_kv.cpp`.
   - Reduce the native backend's internal repeats.
   - Reduce or categorize the `system_diagnostics_idf.cpp` ~
     `core_os_stm32.cpp` groups and the KV store groups.
   - Decide on `native_file.cpp` ~ `host/cli/src/main.cpp`.
   - Keep the ESP-IDF stack mark in bytes (`StackType_t` is one byte there).
   - Tests: the native `core_os` and `lfs_kv` tests, and new ones for any
     shared pure logic (fixed-task rows, argument checks).
4. **ESP-IDF platform.**
   - The pool mutex helper.
   - The unwind ladders in `pcnt_pool.cpp`, as one cleanup path that keeps
     the order of the unwind steps.
   - The shared shapes in `esp_motor`, `encoder` and `esp_servo` (headers
     and sources).
   - The `bus_master_idf` ~ STM32 `bus_master` I2C and GPIO groups, and the
     UART transport semantic group.
   - `diag_error_category.hpp`.
   - Hardware calls and their order don't change. Use the native bus tests
     where the shared code is pure; the S3 builds check the rest.
5. **Module adapters (D-46).**
   - The open-or-null helper for every motor, servo and reset-line adapter
     (ESP-IDF, STM32, native), including the STM32-only motor ~ servo group.
   - The reset-line semantic group (D-37) and the servo and motor seam
     groups.
   - Keep bind-before-claim order, failure details and the encoder filter
     report.
   - Tests: the native motor hardware, servo and aux reset-line tests.
6. **Aux controller.**
   - One response-send helper in `aux_controller/common/src/link_slave.cpp`
     for its encode-then-send repeats. Bytes, message IDs and reject reasons
     don't change.
   - The S3 aux `i2c_slave.hpp` ~ `spi_slave.hpp` groups.
   - The F411 ~ H723 `device_identity.cpp` group: reduce it, or explain it
     in the PR.
   - Review `seam_hal.cpp` and 9c's `runtime/stm32` against the deep run of
     step 1.
   - Tests: `aux-native` (link slave, target and runtime tests), plus the
     `aux-s3` and `aux-f411` builds.
7. **Tools.** Share the CMake configure and build steps of
   `fixture_build_steps` and `stm32_build_steps` in `tools/bench_fw.py`
   (D-44). Tests: `tools/tests/test_bench_fw.py`.
8. **Baseline, docs, sizes and checks.**
   - Run `python tools/dup.py update`.
   - Give each kept group a category, reason and the fields its category
     needs. In the PR, explain each reported group scoring 5 or more that
     stays.
   - Update the READMEs of `core_os`, `rtos_util`, the module seams, `core`,
     the new component, `aux_controller/common` and the ESP-IDF HALs.
   - Compare the image sizes with step 1. Take any growth to the user
     before closing the size check.
   - Add notes for X5 and X9a to the roadmap.
   - Run `python tools/validate.py affected`.

Part 1 needs nothing from the PC. With ESP-IDF and the Arm toolchain
installed in the cloud, every size is measured there.

## Part 2 on the bench PC (`/bench-run`)

Run after #331's own Part 2, on the same bench. Follow
[bench.md](../../docs/bench.md): the shared locks, unloaded boards with the
motor and driver supply off, approval before each flash, rewiring and pin
drive, and the configuration restored afterwards. An unavailable board or
harness becomes a deferral in the
[hardware checklist](../hardware-checklist.md), with its pass criteria.

- **B0.** Measure any image size that Part 1 couldn't build, before and
  after, with the same settings.
- **B1. ESP32-S3 bare.** `python tools/hil.py affected` and at least
  `HIL-CORE-SMOKE`, `HIL-CORE-LAYOUT`, `HIL-PROTOCOL`, `HIL-IDENTITY`,
  `HIL-OTA` (descriptor), `HIL-AFFINITY` and `HIL-STACK-NORMAL` (periodic
  task placement and stacks), `HIL-WATCHDOG`, `HIL-CLOCK`,
  `HIL-MOTOR-FUNCTION`, `HIL-MOTOR-POOL`, `S5-1-FUNCTION`, `S5-1-POOL` and
  `HIL-AUX-BARE`. The review confirms the normal image, the saved layout,
  disarm and the `bench-crash` refusal.
- **B2. H723 bare.** `HIL-H723-MOTOR`, `HIL-H723-SHARED`, `HIL-H723-CDC`,
  `HIL-H723-STACK`, and the install and rollback cases that read the
  descriptor (`HIL-H723-INSTALL-RESET`, `HIL-H723-UNCONFIRMED-ROLLBACK`).
- **B3. H723 with the S3 aux** (the devkit, or the main S3 as in 9b). Run
  `aux_hil_bench.py --main h723`:
  - `bare`;
  - `steady` over SPI 10 MHz, I2C 400 kHz and I2C 100 kHz;
  - `closed-loop` over SPI and I2C 100 kHz at 4096 and 3072 B.
- **B4. H723 with the F411 aux on SPI** (the 9c harness). Run `bare`,
  `steady`, `hello`, `reset` and `closed-loop` at 4096 B.

## Gate and exit criteria

- CI runs the affected jobs. `ci:full` stays off.
- Until the PR is retargeted, CI compares against 9c. After that, the
  affected jobs against `main` must pass.
- The duplication gate shows 0 new, grown or stale groups, and no
  `existing` group that X4 owns.
- The PR explains every kept reported group scoring 5 or more.
- Native tests cover the changed pure logic, and the descriptor bytes are
  unchanged.
- The PR records matching image sizes for the S3, H723, S3 aux and F411,
  and growth only with the user's approval.
- B1–B4 pass, or are deferred with their pass criteria.
- The PR stays a draft until Part 2 is done.
