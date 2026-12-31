# T10a — Selection by case, unwired

[Roadmap](roadmap.md#t10a--selection-by-case-unwired) · Design [§11](design.md#11-selection-by-changed-paths) ·
Decisions D-35, D-75, D-78 and D-79 · Finding HWT-08,
[issue 512](https://github.com/drivelinkorg/drivelink_v2/issues/512).

`--changed` picks the cases about the changed code instead of whole groups. One table names the areas of the
code, their paths and their cases. `simulation` SIM10 later adds a field to it.

**Two parts.** Part 1 is the code, in a cloud session without a board. Part 2 is the bench PC, with
`/bench-run`.

**Beside other phases.** T7, T8 and T9a run at the same time. This phase doesn't change what groups and
`everything` select, `selection.by_groups`, the case files or the ledger. See [Merging](#merging).

## Part 1: steps

1. **The table,** `tools/hilrun/areas.toml`, and its reader `tools/hilrun/areas.py`.
   - An area has a name, a line on what it is, `portable` paths, `platform` paths and `cases`, which are checklist IDs
     of the [ledger](../../host/test/hil/coverage.toml). A shared ID so selects on each main that has the case.
   - The first area that holds a path wins. Paths use the pattern forms of `changed.py` today.
   - `boards` is optional and only narrows what the CI map says, where that map is coarse: the S3's and the
     H723's own files in `hwcaps/`.
   - `by_hand` is optional and names checks of `other_checks.toml` by their `path`, such as `aux_hil_bench.py`.
   - An area without cases says why (`reason`): simulated and native code that no image builds, F411 drivers.
   - The start is [the draft below](#draft-of-the-table). The safety list is that of simulation/D-24, split into core
     safety, S3 update, H723 loader, and H723 watchdog and startup.
   - The reader refuses an unknown key, a double area name and an area with neither cases nor a reason.
   - Tests, in `tools/tests/hil/test_areas.py`: the reader; every ID is in the ledger; every ID with a case on a
     main is in an area. A case that only its own test file selects isn't enough and fails.
2. **Every firmware file has an area.** A test in `tools/tests/repo/code` (the `gen` check, which every change selects)
   goes through `git ls-files`: each file that an S3 or H723 build reads, by the CI map, is in an area.
   Vendored code and `cmake/` included. Documents, notices and native tests are left out. The message names the table.
   The test must not need pytest or pyserial, since `gen` doesn't install them.
3. **The cases of a test file,** in `tools/hilrun/uses.py`, from the source with `ast`, without importing it.
   - It covers `host/test/hil`, `host/test/bench`, `host/test/*.py` and `firmware/test/uart_comm`. Besides imports it
     counts the names of scripts in strings (`'smoke_core_firmware.py'`), imports inside functions, and fixtures of the
     same file.
   - Within a case file it goes by function: a change in `hardware_smoke.py` selects `test_hardware_smoke`, not all of
     `test_core.py`. A change of the case file itself selects all its cases.
   - What `conftest.py`, `_helpers.py`, `bench/__init__.py` or `tools/hil.py` import isn't followed: these files are the shared
     harness (step 4). A module of `bench/` that a case imports by name and the shared files don't, such as `stacks.py`
     or `h723_recovery.py`, selects its cases. Where both hold, both count.
   - Data files that a case reads (`stack_baseline*.json`) are entries of the table.
   - If the walk can't resolve a use, it selects more, not less.
   - Tests: `motor_smoke.py`, `hardware_smoke.py`, `aux_smoke.py`, `smoke_protocol_firmware.py`, `_conformance.py`, `time_smoke.py` against
     the cases that use them, read by hand; a script name in a string; a made-up file with an import inside a function.
4. **Shared host and harness code** is an area of its own on both mains (D-78): `host/cli/`, `host/libdrivelink/`,
   `tools/hil.py`, `tools/hilrun/`, `tools/bench_fw.py`, `tools/s3_images.py` and what they import, and the shared harness files. It selects the short
   set: startup, pinless conformance, and the safety cases on the normal and the bench image.
   - `tools/validation/` and `tools/setup_linux.sh` stand in every CI check's inputs. They don't make a path concern a board.
5. **The selection,** `changed.py` rewritten; `S3_RULES`, `H723_RULES`, their path lists and `Scope` go.
   - The board comes from the inputs of `fw-s3`, `fw-s3-hil-app` and `fw-h723` in `checks.py`, the cases from the table and from
     step 3. The result is a `Selection` with `ids`, so `run`, `--only` and the report work as with `--ids`.
   - Each main that a firmware path concerns also runs its startup case (`HIL-CORE-SMOKE`, `HIL-H723-CDC`).
   - A path in a board's build that no area holds selects every unwired case of that board, and the output says so.
   - The table also holds the wired fixture cases of both mains, which today's rules select too. They are listed and stay
     "not run" without `--confirm-pins`.
   - `GENERIC_PATHS` stays, moved into the table. A path on it repeats the selected unwired cases of the normal image on
     generic, OTA apart. The smaller set of D-33 is T8's.
   - A git error stays an error.
6. **The report.** `list --changed` and the notes of a run show for each board: the areas with their files, the number of
   wired cases among the selected, changed paths that no hardware test covers, and changed or affected checks that are
   run by hand (`by_hand`, or the script itself is the `path` of an entry in `other_checks.toml`).
   - "Not covered" lists only paths in a firmware build or among the bench scripts, not the GUI or documents.
   - `Changed.to_dict` holds `base`, `worktree`, `files`, `areas`, `uncovered`, `by_hand`, `notes`, `reason`. `listing.VERSION` goes up, since
     `groups`, `images`, `only` and `matched` go.
7. **Tests of the rules,** `test_changed.py` rewritten, `test_list.py` and `test_selection.py` adapted:
   - Every example of issue 512: STM32-only code selects nothing on the S3; `smoke_h723_cdc.py` its cases;
     `h723_uart_bench.py`, `pin_drive_bench.py` and `ros_command_check.py` no case but their check by hand; `install_smoke.py` nothing;
     `aux_controller/` no unwired case but the wired aux check.
   - `host/cli/`, `host/libdrivelink/` and `tools/hil.py` select cases on every board.
   - `safety.cpp` selects no recovery case; the loader does; `diag_codes.yaml` counts as core safety.
   - A FreeRTOS kernel file, an ST driver, TinyUSB, littlefs and `cmake/` select cases of the boards that build them.
   - An unknown path, a deleted file, both sides of a rename, and several paths together.
   - One test for each property that a present test has, or the reason in the PR why it went.
8. **Comparison** of old and new over the last 50 merged PRs of `origin/main` (first parents; the clone must have the
   history). The script isn't merged; it takes the old rules from `git show origin/main:tools/hilrun/changed.py`.
   - A table in the PR: for each PR the cases old and new, the unwired minutes of both by the [times below](#case-times), and the
     areas. Then the median and the 90th percentile.
   - **Each case that some PR loses** gets a reason, grouped by area and case. A loss without a good reason is a
     mistake in the table: fix it there.
9. **Documents:** the README of `hilrun` (the table, how to add an area), `host/test/hil/README.md`, `docs/development.md` (`--changed`),
   `docs/bench.md` (S3 images, which names `GENERIC_PATHS`), [adding a module](../../docs/adding-a-module.md) (a new component joins the table), and design
   §11 if the code ended up different. Roadmap notes for T10b: how a wired pair and a new case join.

## Part 2: bench PC

- **B0.** `python tools/hil.py list all --changed` on the PR's branch: the selection is the expected one and the times are real.
  Compare the minutes with those of step 8.
- **B1.** `python tools/hil.py run all --changed`: both mains, nothing wired, about 7 to 15 min. Every selected unwired case
  passes, wired ones are "not run", and both boards are restored. One row in the hardware log for each board.

## Gate

- Affected CI jobs; no `ci:full`.
- The comparison of step 8 in the PR, with a reason for each lost case, and issue 512 right in every example.
- Part 2.

## Exit criteria

- `--changed` selects by case on both mains, and the old rules are gone.
- An unwired case that no area reaches, an ID that doesn't exist, and a firmware file without an area each fail a test.
- A subagent has reviewed the PR and its findings are fixed.
- The PR has `Fixes #512`.

**Size:** about 1,200 changed lines. D 6, I 9.

## Merging

The phases beside this one may merge first. Before Part 1 ends, and again before the PR is ready, merge `origin/main`:

- **T8** renames, adds and merges IDs. The tests of step 1 then name what the table lacks. If T8 brought the set of
  D-33 for generic, `--changed` uses that set, from T8's place, in place of repeating every selected case.
- **T3** adds modules to `host/test/bench/` that no case imports. They select nothing.
- **T9a** changes when a wired case may run, not which one is selected.
- **Decision numbers:** if D-78 or D-79 is taken by then, renumber those of this PR.

## Facts found while planning

- **A prototype** of the table, over the last 50 merged PRs (at `c76756e6`), unwired minutes with build and flash:

  | | Median | 90th percentile |
  |---|---|---|
  | Old rules | 31 | 49 |
  | New, generic repeats the selected cases | 12 | 42 |
  | New, generic with a set as in D-33 | 12 | 37 |
  | New, but harness changes take every unwired case | 33 | 39 |

- 30 of the 50 PRs select something, 31 by the old rules. PRs 537 and 477 then select no case: 537 changed only
  `aux_update_smoke.py`, which no bench case uses, and 477 the S3 aux's settings and `pin_drive_bench.py`, a check by hand.
- PR 508 selects something only in the prototype, through `cmake/thread_sanitizer.supp`. The sanitizer files in `cmake/`
  (`DriveLinkSanitize.cmake`, `sanitizer_control.cpp`, `thread_sanitizer.supp`) enter no image, so they belong to the first area of the draft.
- Without an area, the prototype left 13 files that a firmware build reads by the CI map: ten in `firmware/test/uart_comm/`,
  `VERSION`, `tools/stamp_app_descriptor.py` and `vendor/.gitattributes`. It covered them by hand or not at all: give them areas.
- `hil-unit` doesn't run when only firmware changes. So the test of step 2 is in `gen`, which reads the whole tree.
- `HIL-AFFINITY`, `C2B-CROSS-CLOCK` and `M10B-CROSS-CLOCK` were in no area of the prototype. The draft below places them.

### Draft of the table

From the audit's [areas](../simulation/audit-hardware-tests.md#5-areas), whose `areas.py` has the exact patterns, with the changes found in
the prototype. Read the code before moving a path. "Pins" are the wired cases that measure that output.

| Area | Paths beside the audit's | Cases |
|---|---|---|
| Not in an image | `i2c_sim/`, `native.cmake`, `*/backend/native/`, `mod_aux_link/src/native/`, `mod_bus/src/sim/`, `protocol/test/`, `hwcaps/test/`, the sanitizer files in `cmake/`, F411 slave drivers, `cmsis_device_f4`, `stm32f4xx_hal_driver`, `stm32_open_pin_data` | None |
| Core safety | `core` (`safety`, `loop`, `core`, `command_system`, `command_service`, `arm_state`, `connection_guard`, `core_link`), periodic task, ESP-IDF core_os and crash capture, S3 `main.cpp`, `diag_table.cpp`, `diag_codes.yaml` and its header | `HIL-SAFETY`, `HIL-SAFE-MODE`, `HIL-SAFETY-BENCH`, `HIL-WATCHDOG`, `HIL-MOTOR-STALL`, `HIL-LOOP-ATTRIBUTION`, `C2B-RESET`, `*-DISARM`, `*-WATCHDOG` |
| S3 update | `boot`, `safe_mode`, `ota_service`, `link_service`, `boot_info`, `ota`; `ota_idf`, both app descriptors of the S3, `partitions.csv`, `sdkconfig*`, `Kconfig.projbuild`, `stamp_app_descriptor.py` | `HIL-OTA`, `HIL-SAFE-MODE`, `HIL-WATCHDOG`, `HIL-LINK-RATE`, `HIL-H723-UNCONFIRMED-ROLLBACK` |
| H723 loader | `bootloader/`, `linker/`, memory map, `boot/`, `flash/`, `nor/`, `octospi/`, `fw_update/`, `ota_stm32`, `rom_jump`, `sram_retention`, `startup_init`, `m7b_bench`, H723 app descriptor | Group `recovery`, `HIL-SAFE-MODE`; `fw_update/` is only in the STM32 builds, though the S3's CI inputs hold it, so `boards` narrows it to the H723 |
| H723 watchdog and startup | `iwdg/`, `cortex_m/`, `fault_handlers`, core_os `watchdog`, `core_os_stm32`, `crash_report*`, `periodic_task_stm32`, `timer_*`; `platform_hooks`, `app/` | Those of core safety, `HIL-H723-STARTUP-WATCHDOG`, `HIL-H723-STARTUP-HOLD`, `HIL-H723-SELFTEST`, `HIL-H723-FIXTURE-QUAL` |
| Motor cutoff | `pwm_dir.cpp`, motor `shared_logic.hpp` | `HIL-SAFETY`, those of Motor, `*-DISARM`, `*-WATCHDOG` |
| Servo cutoff | `servo_pwm.cpp`, servo `shared_logic.hpp`, `hardware.hpp` | `HIL-SAFETY`, those of Servo, `*-DISARM`, `*-WATCHDOG` |
| Aux link of the main | `mod_aux_link/`, `reset_line_idf.cpp`, `aux_update*`, `protocol/*/aux_link/`, `aux_controller/common/include/` | `HIL-AUX-BARE`; by hand: `aux_hil_bench.py` |
| Aux firmware | `aux_controller/` | None; by hand: `aux_hil_bench.py` |
| Storage | Key-value stores, littlefs backend, `vendor/littlefs/`, `persistence`, `config_blob`, `nor_bus.hpp` | `HIL-CORE-SMOKE`, `HIL-CORE-LAYOUT`, `HIL-CONFORMANCE` |
| Core services | Rest of `core/` | `HIL-CORE-SMOKE`, `HIL-CORE-LAYOUT`, `HIL-SOURCES`, `HIL-IDENTITY`, `HIL-CAPTURE-MOCK`, `HIL-TESTGEN-MOCK`, `HIL-CONFORMANCE`, `HIL-AFFINITY` |
| OS layer | Rest of `core_os`; `os_base`, `rtos_util`, `diag`, `vendor/freertos_kernel/`, `FreeRTOSConfig.h`, H723 `clocks` | `HIL-CLOCK`, `HIL-H723-TIME`, `HIL-STACK-*`, `HIL-H723-STACK*`, `HIL-LOOP-ATTRIBUTION`, `HIL-WATCHDOG`, `*-CROSS-CLOCK` |
| Host link | `link/`, `uart_comm/`, `usart/`, `usb/`, `uart_link`, the UART app, `tusb_config.h`, `usb_identity.h`, `vendor/tinyusb/` | `HIL-PROTOCOL`, `HIL-SOURCES`, `HIL-LINK-RATE`, `HIL-UART-APP`, `HIL-CLOCK`, `HIL-H723-CDC`, `HIL-H723-TIME`; by hand for `usart/` and `uart_link`: `h723_uart_bench.py` |
| Motor | Rest of `mod_motor`; `cascade`, `pid`, `velocity_estimator`, `motor_hal`, `rotary_encoder_hal`, `motor_hw_idf.cpp` | `HIL-MOTOR-MOCK`, `HIL-MOTOR-FUNCTION`, `HIL-MOTOR-POOL`, `HIL-H723-MOTOR`, and the pins: PWM, reversal, encoder |
| Servo | Rest of `mod_servo`; `servo_hal`, `servo_hw_idf.cpp` | `S5-1-FUNCTION`, `S5-1-POOL`, and the pins: `S5-2`, `M10B-SERVO` |
| STM32 timers and pins | `tim/`, `gpio/`, `module_adapters/` | `HIL-H723-MOTOR`, `HIL-H723-SHARED`, and the pins of the H723 |
| IMU | `mod_imu_i2c/`, `imu_fusion/`, `vendor/xio_fusion/` | `HIL-IMU-MISSING`, `HIL-CONFORMANCE` |
| Buses | `mod_bus/`, `bus_master/`, both platforms' masters, `bus_irqs.cpp` | `HIL-IMU-MISSING`, `HIL-AUX-BARE` |
| Pins | `hwcaps/`, `pin_drive`, `tools/hwcaps/model.py`, `emit_cpp.py` | `HIL-MOTOR-POOL`, `HIL-CONFORMANCE-GPIO`, `HIL-H723-SHARED`; by hand: `pin_drive_bench.py` |
| Wire library | Rest of `protocol/` | `HIL-PROTOCOL`, `HIL-CONFORMANCE` |
| Catalog and mocks | `module_catalog/`, `mod_mock/`, `module_seams/`, rest of `module_adapters_idf/` | `HIL-CONFORMANCE` |
| Targets | Rest of both targets; STM32 `cmake/`, `config/`, `cortex_m7/`; `cmsis_core`, `cmsis_device_h7`, `stm32h7xx_hal_driver`, `cmake/`, `VERSION` | `HIL-STACK-NORMAL`, `HIL-H723-STACK` |
| Fixture | `fixture/`, `bench/fixture.py` | `*-PICO`, PWM, encoder, `*-CROSS-CLOCK`, `C2B-RESET`, `HIL-H723-FIXTURE-QUAL` |
| H723 over OTA | `tools/h723_ota.py`, `stamp_h723_descriptor.py` | `HIL-H723-UNCONFIRMED-ROLLBACK` |
| Shared host and harness | Step 4 | `HIL-CORE-SMOKE`, `HIL-H723-CDC`, `HIL-CONFORMANCE`, `HIL-SAFETY`, `HIL-SAFETY-BENCH` |

### Case times

Medians in seconds from the bench PC's kept runs on 2026-12-29, since a cloud session has none. Several values are variants. Beside its cases
a run needs 60 s for each image and, on the S3, 2.4 s for each case; `normal` is always built. For a case without a time, take 60 s.

- **S3:** `HIL-AUX-BARE` 26, `HIL-CAPTURE-MOCK` 26, `HIL-CONFORMANCE` 48, `HIL-CONFORMANCE-GPIO` 76, `HIL-CORE-SMOKE` 15, `HIL-PROTOCOL` 4,
  `HIL-CORE-LAYOUT` 9, `HIL-SAFE-MODE` 13, `HIL-SAFETY` 9, `HIL-SAFETY-BENCH` 12, `HIL-WATCHDOG` 17, `HIL-SOURCES` 81, `HIL-IDENTITY` 23,
  `HIL-IMU-MISSING` 21 + 21, `HIL-LINK-RATE` 9, `HIL-AFFINITY` 20, `HIL-STACK-NORMAL` 56, `HIL-STACK-BENCH` 55, `HIL-MOTOR-MOCK` 35, `HIL-MOTOR-STALL` 35,
  `HIL-MOTOR-FUNCTION` 15, `HIL-MOTOR-POOL` 21, `HIL-OTA` 68, `S5-1-FUNCTION` 41, `S5-1-POOL` 24, `HIL-TESTGEN-MOCK` 26, `HIL-CLOCK` 183,
  `HIL-UART-APP` under 1 for all 22. Generic takes about the same.
- **S3, wired:** `C2B-PICO` 3, `C2B-PWM` 18, `S5-2` 24, `C2B-REVERSAL` 10, `C2B-DISARM` 10, `C2B-WATCHDOG` 10, `C2B-ENCODER` 19, `C2B-CROSS-CLOCK` 11, `C2B-RESET` 6.
- **H723:** `HIL-CONFORMANCE` 53, `HIL-SAFE-MODE` 23, `HIL-SAFETY` 12, `HIL-SAFETY-BENCH` 15, `HIL-WATCHDOG` 18, `HIL-LOOP-ATTRIBUTION` 29, `HIL-H723-CDC` 4,
  `HIL-H723-TIME` 186 + 189, `HIL-H723-STACK` 5, `HIL-H723-STACK-BENCH` 5, `HIL-H723-MOTOR` 19, `HIL-H723-SHARED` 17.
- **H723, wired:** `M10B-PICO` 5, `M10B-PWM` 25, `M10B-SERVO` 28, `M10B-SHARED-FORCE` 25, `M10B-REVERSAL` 15, `M10B-DISARM` 15, `M10B-WATCHDOG` 15, `M10B-ENCODER` 26,
  `M10B-CROSS-CLOCK` 76, `HIL-H723-FIXTURE-QUAL` 12, `HIL-H723-INSTALL-RESET` 148 + 77 + 77, `HIL-H723-UNCONFIRMED-ROLLBACK` 49, `HIL-H723-ROLLBACK-RESET` 51 + 49,
  `HIL-H723-ERASED-HOLD` 63, `HIL-H723-STARTUP-HOLD` 78 + 89 + 138, `HIL-H723-STARTUP-WATCHDOG` 87 + 86, `HIL-H723-SELFTEST` 120, `HIL-H723-INSTALL-TIME` 107.
