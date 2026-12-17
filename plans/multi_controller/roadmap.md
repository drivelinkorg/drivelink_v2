# Multi-controller support — Roadmap

How the [design](design.md) gets built: phases M0 to M14, each one or more
PRs into `main`. The v13 wire phase (M4) is the exception: its sub-phases
are PRs into a short-lived `multi_controller-v13` branch, promoted into
`main` once (D-56). The phase table is in [status.md](status.md), the
decisions in [decisions.md](decisions.md), and each phase's progress,
results and handoff in its PR description. Notes for a later phase go in
that phase's section below. Handoffs written before 2026-12-14 are frozen in
[handoffs.md](handoffs.md).

This file gives each phase its **scope**, **gate** and **dependencies**.
When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from the phase's section below.

---

## Workflow

The `/multi-phase` skill runs this workflow:
[`.claude/skills/multi-phase/SKILL.md`](../../.claude/skills/multi-phase/SKILL.md)
for Claude Code, with `.agents/skills/multi-phase/SKILL.md` a short stub
for Codex and Antigravity.

1. **Start.** Branch `multi_controller-phase-<id>` from the latest `main`.
   Then read only:
   1. the phase's row in [status.md](status.md) and the rows it depends on;
   2. this phase's section below, with its notes, and the Validation and CI
      section;
   3. the sections of the [design](design.md) the phase implements, and the
      [decisions](decisions.md) they cite;
   4. the PR descriptions of the phases it builds on (for phases merged
      before 2026-12-14, their section in [handoffs.md](handoffs.md));
   5. every `CLAUDE.md` on the paths the phase touches.

   A phase that needs an earlier phase's code starts only after that phase
   is merged. Nothing is stacked on an open branch.
2. **Plan with the user.** Before any code, agree the phase's detailed plan,
   a few questions at a time, each with options and a recommendation first.
   Record it once in `phase-<id>.md`: the files, the ordered steps with the
   tests for each, the gate, the bench runs and the exit criteria. Then push
   the branch and open a **draft PR**: its description is the phase's
   record from then on.

   A phase over about 4000 changed lines (code, tests and docs; generated
   outputs not counted) splits into sub-phases (`M2a`, `M2b`, …), each
   with its own branch, draft PR and status row.
3. **Build.** Implement step by step. Tests land with the code they test,
   and pure logic gets native tests. New components get a README, and
   affected READMEs and docs change in the same PR. Progress is ticked in
   the PR description's step list, not in the repo.
4. **Check.** Run the phase's gate with zero warnings, plus its bench runs.
   Bench work follows [docs/bench.md](../../docs/bench.md). Ask before
   driving output pins, except under the standing approval for declared
   unconnected pins (on the H723 only after M10's qualification, D-74). Missing
   hardware makes a check deferred: record it in the
   [hardware checklist](../hardware-checklist.md) with a named later phase.
   Each actual run gets one short row in the [hardware log](../hardware-log.md);
   the numbers go in the PR description.
5. **Close.** Write the validation results and the handoff into the PR
   description, set the status row to `in review` in the last commit, and
   mark the PR ready for review, naming what ran locally and what is left
   to CI. Stop for the user before the next phase.

Design changes found along the way are made in [design.md](design.md) in
the same PR, logged in [decisions.md](decisions.md) and named in the PR
description.
Ask first before changing a safety rule or the wire, as the root `CLAUDE.md`
requires. The v13 wire changes listed in design §6 are already agreed;
their exact encodings are planned with the user in M4a–M4c.

## Continuity

- **Inside a phase.** The draft PR's description holds the step list,
  ticked as steps finish, and says what is half done when a session stops.
  A session that stops mid-step commits its work in progress (never a
  stash) and pushes it. `phase-<id>.md` changes only if the user agrees a
  change to the plan.
- **Across phases.** The PR description's handoff tells later phases:
  - what they can now use, with links to the READMEs,
  - known limits,
  - deviations from the design.

  A note for a specific later phase goes in that phase's section below, in
  the PR that learned it. A phase that changes a later phase's scope edits
  it here in its own PR. Deferred work always moves into a named later
  phase.
- **Other lines.** Aux Phases 9–12 and HIL D–E also branch from `main`.
  A multi-controller phase that changes their assumptions edits their
  scopes ([aux implementation plan](../aux_controller/implementation.md),
  [HIL roadmap](../hil_automation/roadmap.md)) in its own PR. Expect
  conflicts with them in `tools/validate.py`, `docs/bench.md`, `host/test/`
  and `aux_controller/`.
- **Bench state.** Each phase that touches the bench leaves the
  [board state](../hardware-checklist.md#board-state) current.
- **All phases.** Nothing in the repo may be named `aux`, with or without
  an extension: Windows reserves the name. Never use a bare `git stash` in
  worktrees.

## Validation and CI

- **CI is the gate; local checks are for iterating** (D-63, D-64,
  [checks before a PR](../../docs/development.md#checks-before-a-pr)):
  - Locally, use the rows of that table for the areas the PR touches,
    `--only` while building and `quick` before pushing, at zero warnings,
    plus the phase's bench runs. No local `full`.
  - A phase that adds or changes a check or a toolchain runs that check
    once locally on Windows.
  - The `ci:full` label runs every CI job on both architectures. It goes on
    M1 (paths everywhere), M6 and M9 (new checks and a toolchain), and the
    M4 promote. M5's change to `tools/validate.py` already selects every
    job.

  The table gains rows as the checks appear:

  | What changes | Checks to iterate with besides `gen` and `native` |
  |---|---|
  | `hwcaps/`, its generators or board YAML | the `hwcaps` tests, `fw-s3`, `fw-h723` (once it exists), `host-win`, `aux-native` |
  | `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`, the Arm toolchain or `vendor/` | `fw-h723`, and `aux-f411` once it exists |
  | `firmware/platforms/esp_idf/`, `firmware/targets/esp32s3/` | `fw-s3` (and `fw-s3-hil-app` for the link layer or its config), `aux-s3` for the shared HALs |

- **CI.** Each new check gets its scoped inputs (so `--affected` picks it),
  a `CI_JOBS` entry and a CI job. `CiJobsTest` fails when they disagree.
  PRs into `multi_controller-v13` run what `--affected` picks, and the v13
  promote PR into `main` runs everything.
- **The PR names** which checks ran locally, at which commit, and which are
  left to CI.

---

## Hardware on hand

- The S3 bench: the main board (COM3/COM4) and the aux devkit (COM5), see
  [docs/bench.md](../../docs/bench.md).
- A WeAct MiniSTM32H723. On 2026-12-10 it enumerated in ROM DFU as
  `0483:DF11`.
- No SWD probe, spare USB-UART adapter or logic analyzer (D-30). The RP2350
  (HIL fixture) arrives in a few days.

---

## M0 — Plans

- **Scope:** decisions, planning aid, this design, roadmap and
  status, the `/multi-phase` skill, and edits to the aux Phase 9 and 10
  scopes and a HIL note (D-60). The findings file of the session before was
  deleted here; its code-level facts became status notes (D-62), now in
  [handoffs.md](handoffs.md).
- **Gate:** plans-only; `gen` if any `docs/` or skill text changes.
- **Depends on:** nothing.

## M1 — S3 project move and check names

[Implementation checklist](phase-m1.md).

- **Scope:** move the IDF project from `firmware/` to
  `firmware/targets/esp32s3/` (its `CMakeLists.txt`, `main/`,
  `sdkconfig.defaults` and fragments, `partitions.csv`, project Kconfig,
  and `firmware/notices/` as `firmware/targets/esp32s3/notices/`, D-76).
  `firmware/components/` and `firmware/test/` stay. Rename the checks to
  `fw-s3`, `fw-s3-hil-app` and `fw-s3-package` (D-51). Follow the move in:
  - `tools/` (`validate.py`, `dev.py`, `bench_fw.py`, `package_fw.py`,
    `jtag.py`, `version.py`, `hil.py`);
  - `.github/workflows/`, `CI_JOBS`, `.vscode/tasks.json`;
  - the docs, the guide, `firmware/CLAUDE.md`, the root `CLAUDE.md`;
  - `docs/bench.md` and the HIL harness paths;
  - verify the existing drivelink-hil-ops integration through `tools/hil.py`
    at the tested commit (D-78).

  Traps found in review:
  - the no-log filter in the project `CMakeLists.txt` builds its
    first-party paths from `${CMAKE_SOURCE_DIR}/components` and `/main`;
    after the move it must name `firmware/components` (and, from M2,
    `firmware/platforms/esp_idf`), or `fw-nolog` silently keeps the
    first-party logs;
  - IDF stops finding `firmware/components/` on its own, so the project's
    `EXTRA_COMPONENT_DIRS` names it;
  - `package_fw.py` and the `validate.py` notices step read
    `firmware/notices/`; `tools/tests/test_partitions.py` reads the partition
    table by path.

  Behaviour-neutral: the built app must match the pre-move build apart from
  paths in its build metadata.
- **Gate:** CI with `ci:full`, which includes `fw-nolog`. The bare suite on
  the S3 (`tools/hil.py run --suite bare`) with the moved build.
- **Depends on:** M0, and the CI-gate rule
  ([#224](https://github.com/drivelinkorg/drivelink_v2/pull/224)) merged.

## M2 — Platform layer on the S3 (behaviour-neutral)

### M2a — FreeRTOS backend, host link and identity

[Implementation checklist](phase-m2a.md).

- **Scope:**
  - Add the shared FreeRTOS `core_os` backend (D-31) and move IDF-specific
    `core_os` sources to `firmware/platforms/esp_idf/`.
  - Split `uart_comm` into `components/link/` and the IDF UART transport.
    The link owns its RX and TX workers (D-32, D-79).
  - Migrate `CoreLink`, the diagnostics reporter, startup and the
    standalone UART app. Add the platform identity source and make the
    CMake and validation paths discover the new sources.
- **Gate:** `quick`, `fw-s3`, `fw-nolog`, `fw-s3-hil-app`, `aux-s3`, the
  bare suite and the UART HIL campaign (`--suite nightly --only test_uart_comm`).
- **Depends on:** M1.

### M2b — Buses, HAL and module backends, header and build cleanup

[Implementation checklist](phase-m2b.md).

- **Scope:** add the SPI/I2C master seam. Move `motor_hal`,
  `rotary_encoder_hal`, `servo_hal`, the IDF parts of `mod_bus` and the
  remaining module `src/idf/` backends into `firmware/platforms/esp_idf/`.
  Finish removing IDF types and logging from shared headers, extend the
  remaining CMake files to the three-build pattern, and update the aux S3
  component paths. The wire error category waits for v13.
- **Gate:** `quick`, `fw-s3`, `fw-s3-hil-app`, `fw-nolog`, `aux-s3`, the
  bare suite and the UART HIL campaign. The main and both aux S3 builds
  pass with the relocated backends.
- **Depends on:** M2a.

## M3 — `hwcaps`

Splits into M3a and M3b (~5,300–7,200 non-generated lines combined).

### M3a — Core library, checker, `vendor/` tool and MCU generator

[Implementation checklist](phase-m3a.md).

- **Scope:**
  - The `hwcaps/` pure C++20 library (D-17, D-21): types, MCU/board data model, bounded allocation-free checker (§5), and the registry of MCU kinds, board ids, and link transports.
  - The first `vendor/` entry, `STM32_open_pin_data` (BSD-3-Clause, `STM32H723VGT6` and `STM32F411CEU6`), with `vendor/MANIFEST`, `vendor/.gitattributes`, `vendor/README.md`, and `tools/vendor.py` (`--check`, `fetch`, `verify-upstream`) with unit tests (D-50).
  - The MCU-table and registry generator (`tools/hwcaps/gen.py`, D-26) for ESP32-S3 (hand-written spec), STM32H723VGT6, and STM32F411CEU6, with unit tests under `tools/hwcaps/tests/`, outputs committed and checked in `gen`.
  - `hwcaps/test/` unit tests joined into `native` (`firmware/test/native/CMakeLists.txt`), including `--wrap=malloc` zero-allocation checks for the checker.
  - `tools/validate.py` (`gen` steps and `native` inputs) and `docs/development.md`.
- **Gate:** `gen`, `native`, `quick` locally on Windows (zero warnings); CI (`native-tests` + affected jobs). No S3 firmware or bench changes.
- **Depends on:** M1. Independent of M2.

### M3b — Board YAML, boards, type needs, S3 switch-over and packaging

[Implementation checklist](phase-m3b.md).

- **Scope:**
  - Board YAML schema and generator (D-41): C++ `Board` data, `hwcaps` table hash, and docs pin tables, checked in `gen`.
  - Board files (`hwcaps/boards/`): S3 main devkit (matching `gpio_policy` allowed set), S3 aux devkit SPI/I2C boards, WeAct MiniSTM32H723 (reserve soldered/system pins: crystals, SWD, USB, SPI1+OSPI1 flash, LED PE3, Key PC13; keep TFT LCD, MicroSD, and DCMI pins usable with `BoardUsed`/labels; flag `PA15` `UnsafeAtReset`).
  - Type-need annotations in `protocol/defs/` and their generated `hwcaps` data (D-18, D-29).
  - `hwcaps/package.xml` and ROS/Debian packaging integration (`tools/ros_packages.py`, `tools/package_ros.py`, `tools/version.py`).
  - Add `STM32_open_pin_data` (BSD-3-Clause) to firmware and host notices when S3/host link `hwcaps`; link `hwcaps` into `aux-native` (strict C++20 without extensions).
  - Core checks pins with the S3 board's table in place of `gpio_policy` (behaviour-neutral: same allowed pins), and the IMU bus checks its pins and port on the board (`mod_imu_bno055/src/bus.cpp`); the full checker is M4b1.
- **Gate:** CI with `ci:full` (a new ROS package). Locally `gen`, `native`, `fw-s3`, `host-win`, `aux-native`, `quick`; `ros`, `ros-deb`, `deb`, and `ros-deb-install` left to CI if WSL can't run them. The bare suite on the S3 (pin refusals unchanged).
- **Depends on:** M3a.

## M4 — Wire v13 (on `multi_controller-v13`)

Cut `multi_controller-v13` from `main` after M2b and M3 merge. Each
sub-phase is a PR into it. Firmware, host, vdev, the Python HIL reference
and `docs/protocol/` change together in each one. Each protocol bumps once
(D-66): core 13, diag 4 and agent 4 in M4a, the aux link in M4b2.

### M4a — Identity, errors and system commands

[Approved checklist](phase-m4a.md).

- **Scope:** design §6 items 1 (GET_INFO identity, the length-prefixed
  device id), 2 (registered types, per-target hash), 3 (loop core
  validation), 5 (portable errors), 7 (reboot to loader, on the S3: ROM
  download mode), 9 (link settings on USB: the link pin checks and the
  factory link's closed pins follow the board's link transport). Host: CLI `info`, GUI identity
  and pin names, agent (its device and Online records and its history
  format), ROS, vdev `--board` (D-54). Docs: `core.md`, `agent.md`,
  `diag.md`, `imu.md`.
- **Gate:** `gen`, `native`, `fw-s3`, `fw-s3-hil-app`, `fw-nolog`,
  `host-win`, `agent` (WSL), `ros` and `host-linux` as the PC allows. The bare suite and UART
  HIL on the S3. Reboot-to-loader on the S3 bench.

### M4b — Explicit units, type needs and the device checker

- **Scope:** design §6 item 4 and §5, in two sub-phases:
  - **M4b1** ([approved checklist](phase-m4b1.md)): `unit` params on
    peripheral types (with `ledc_timer` on the S3's `servo_pwm`, D-70) and
    the `HwUnit` item flag (D-86, D-90); the `hwcaps` checker at layout
    validation with a detail per conflict (D-91), unsafe-at-reset outputs
    refused (D-93); the S3 pools take explicit units only (D-68, D-94),
    and the aux's existing CONFIGURE planner passes the unit it picks until
    M4b2; the factory layout moves into the main boards' YAML as their
    default layout, the WeAct's with its loops only (D-83, D-89); the I2C
    `port` of `bus.i2c` and `imu.bno055` becomes the hwcaps `unit` (STM32
    numbers from 1). A v12 layout falls to factory; no migration (D-69).
    - **M4b2** ([approved checklist](phase-m4b2.md)): item 11: the aux HELLO with board id and hash, CONFIGURE
    records with explicit units, `kAnyUnit` gone, the aux link bump (D-25,
    D-29, D-68), `aux_common` on `hwcaps`, the aux devkit boards with
    explicit units, and type-need annotations on the aux-pin types
    (`aux_pwm_dir`, `aux_servo_pwm`, `aux_quadrature`, `aux_cascade_pid`).
    Since M4b1 the S3 aux target already passes the planner's `unit` and
    `freq_slot` to pools that take explicit units only (`s3_hal.cpp`), so
    M4b2 replaces where the unit comes from, not the pools.
- **Gate:** as M4a, plus `aux-native` and `aux-s3`. The bare suite on the
  S3, and the Phase 7 two-devkit aux smoke (disarmed).

### M4c — App descriptor, OTA identity and structured diagnostics

[Approved checklist](phase-m4c.md).

- **Scope:** design §6 items 6 (app descriptor, platform-neutral OTA image
  check, error body) and 8 (task stats, loop placement, crash record), and
  10's diag code (USB link loss, used by M7). The A3 stack gate and the
  loop-affinity smoke read the link, not COM4. `jtag.py` decodes the crash
  record.
- **Gate:** as M4a, plus `fw-s3-package` and `hil-unit`. On the S3: OTA
  (including an interrupted update), the bench crash command and its
  record, and the stack gate from the link.

### M4 promote

[Approved checklist](phase-m4-promote.md).

- **Scope:** merge `main` into `multi_controller-v13` (a last sync PR),
  then a PR into `main`.
- **Gate:** CI with `ci:full`, every job green. Reuse recorded M4a–M4c
  passes if the S3 application and aux firmware inputs and the test paths
  are equivalent after the sync (D-103). Repeat affected cases on the
  promotion head if equivalence cannot be shown. Carry any unrun hardware
  cases in the [hardware checklist](../hardware-checklist.md).

## M5 — Retire the S3 console

[Implementation checklist](phase-m5.md).

- **Scope:** no console text on the S3 (D-38): drop the console output and
  `ESP_LOGx`/`DIAG_*` text, retire `fw-nolog`, and update the firmware
  rules (`firmware/CLAUDE.md`, `components/CLAUDE.md`), `docs/bench.md`
  (COM4) and the HIL inventory. Native USB keeps JTAG and esptool.
- **Gate:** CI (a check retires, so every job runs). The bare and
  bare-bench suites on the S3 with no console capture.
- **Depends on:** M4 promoted.

## M6 — Arm toolchain, `vendor/` and the H723 skeleton

[Implementation checklist](phase-m6.md).

- **Scope:**
  - The pinned Arm GNU Toolchain (`14.3.rel1`, GCC 14.3.1: a `tools/setup_linux.sh` `arm` profile, a
    version-checked `tools/setup_windows.py arm` install), shared with `aux-f411` (D-6).
  - In `vendor/`: CMSIS core, the CMSIS H7 device headers, the H7 LL
    drivers used by M6 (HAL waits for phases that use it), and the FreeRTOS kernel
    (`ARM_CM4F` port per `ARM_CM7/ReadMe.txt` for CM7 `r1p2`), with notices
    entries. TinyUSB and littlefs move to M7.
  - The `firmware/platforms/stm32/` skeleton and
    `firmware/targets/stm32h723/` (toolchain file, single-source memory map
    and linker scripts for the app and bootloader, startup, clocks, caches
    and full MPU map (D-46), and a minimal FreeRTOS + IWDG app: LED blink
    codes, K1 fault/DFU triggers, and versioned SRAM4 crash/handoff record).
  - The minimal sector-0 loader (D-71): POR/BOR ECC guard, magic-word check,
    reset-flags capture, and ROM DFU entry before `.data`/`.bss`/anything starts,
    otherwise a jump to the app in sector 1. M9 grows it.
  - DFU flashing through the STM32CubeProgrammer CLI, found through
    `DRIVELINK_STM32_PROGRAMMER_CLI` (or `PATH`, D-72), and
    `firmware/targets/stm32h723/notices/` (D-76).
  - The `fw-h723` check and its `amd64` CI job (`image-arm`).
  - Verify the facts this phase relies on: RM0468 flash, RAM, wait states and
    that a system reset stops a software-started IWDG, the reset pin states
    (design §19), and AN2606 system-memory entry.
  - Add `docs/adding-a-target.md`.
- **Gate:** CI with `ci:full`, and `fw-h723` once locally on Windows (the
  Windows toolchain install). On the bench: read option bytes, loader-only
  no-app LED code, flash loader+app and start via `-s` and `NRST`, power-cycle,
  force a `UsageFault` and read the crash record's LED code once, and enter
  ROM DFU through the magic word past the ~4 s IWDG timeout.
- **Depends on:** M1, M3 (the `vendor/` manifest tool). Can run in parallel
  with M2 and M4.

## M7 — H723 core bring-up

- **Scope:**
  - Vendor TinyUSB and littlefs (`vendor/MANIFEST` and H723 notices).
  - The STM32 `core_os` backends (D-31): clock and `TaskTimer` on a pinless
    timer and DWT (D-44), memory, atomics, boot info, the crash record.
  - The USB CDC transport on TinyUSB with the detach-DISARM rule (D-35,
    D-36) and the USB identity: a pid.codes test PID and the UID as serial
    (D-52, D-75).
  - Core and the mock types, the littlefs KV on the NOR (D-43, D-107,
    first-party OCTOSPI driver), the IWDG
    supervisor (D-45), the device identity (UID), and the pinless types
    (the four mocks and `controller.cascade_pid`). The WeAct's default
    layout stays loops-only like the S3's (D-117, amending D-89).
  - Reboot-to-loader to ROM DFU.
  - Agent discovery, and `bench_fw.py` DFU flashing. The deploy udev rules
    (`host/agent/deploy/70-drivelink.rules`, shipped in the `.deb`) match
    the H723's USB identity.
  - Measure time sync over CDC (design §7).
  - [M7a](phase-m7a.md): RTOS, platform clock and memory, loader recovery,
    crash record, USB CDC and shared Link. Depends on M4 promoted and M6.
  - [M7b](phase-m7b.md): the OCTOSPI1 NOR and its map, littlefs KV and boot-time
    `kvInit()`, the TIM5 clock and timer adapters, and watchdog supervision. Depends on
    M7a.
  - [M7c](phase-m7c.md): Core and mock layout, USB-loss DISARM, agent discovery, host tools
    and the full bench gate. It reports M7b's stored `KvInitResult` through
    Core diagnostics and runs the deferred M7a and M7b bench checks.
    Depends on M7b.
- **Gate:** `fw-h723`, `native`, `host-win`, `agent`. On the bench: the
  device enumerates, the CLI reads `info`, layouts and params apply,
  SAVE/REVERT survive a reboot, the conformance suite on mock types passes
  by hand, a host-side detach while armed (the PC disables the board's USB
  device with `pnputil`, with approval) DISARMs (D-73), a starved loop trips the
  watchdog with a crash record. If bring-up stalls without SWD, use the
  `debugprobe` escalation (D-39).
- **Depends on:** M4 promoted, M6.

## M8 — Bench and HIL with two main boards

See the [approved phase plan](phase-m8.md).

Before closing M8, revisit the [deferred M4b2 devkit-pair smoke](../hardware-checklist.md#m4b2-aux-link-v3-on-the-devkit-pair) if the S3 aux devkit is available.

- **Scope:**
  - The inventory with several main boards (kind, flash method, ports,
    declared unconnected pins), and one lock per board (D-53).
  - Flashing per kind in the runner (esptool; reboot-to-loader plus DFU),
    and the H723 in the bare suites and conformance.
  - The nightly in drivelink-hil-ops for both boards.
  - The H723's inventory entry with its declared unconnected pins, for
    M10's qualification (D-74).
  - The H723 in the hardware checklist's board state.
- **Gate:** `hil-unit`, `host-win`, `gen`. Bare suites on both boards,
  including one parallel run.
- **Depends on:** M7.

## M9 — H723 bootloader and OTA

Split into two sub-phases (D-139):

- [M9a](phase-m9a.md): the shared update library, the internal flash
  driver, the grown loader and the STM32 OTA backend. Gate: `ci:full`, and
  the bench runs in its plan.
- [M9b](phase-m9b.md): `fw-h723-package` (a separate `package_h723.py`,
  D-148), `bench_fw.py` and the runner updating the H723 over OTA with a
  DFU fallback (D-146).
  Gate: `ci:full`, `fw-h723-package` once locally on Windows, `hil-unit`,
  `host-win`, and one H723 HIL run that updates over OTA and restores.
  Depends on M9a. Starts on main before #274 and #275 reach it (D-148).
- [M9c](phase-m9c.md): the loader's recovery checks as fixture-driven HIL cases, so they no
  longer depend on someone timing an LED by eye (user decision 2026-12-15,
  after the M9a/M9b bench run). Only the boards are available: no load
  switch or switchable hub.
  - Wiring: an open-drain line from the RP2350 to the WeAct's NRST, and
    PE3 (the loader LED) through 330 Ω to a free fixture input read with
    `GPIO_READ`. K1 and BOOT0 stay manual (both are active-high, and the
    fixture never drives 3.3 V onto a target pin).
  - The fixture's `RESET_TARGET` target 2 is the H723 NRST on `GP22`, with
    the LED read on `GP26`: Fixture Protocol v3 (D-149). A hold marks the
    handoff record, and a double NRST within 0.5 s enters ROM DFU (D-150);
    the app reports `OtaLoaderResumed` after a resumed install or rollback
    (D-154).
  - Cases: NRST at measured offsets from the start of the install pattern
    (early, middle and late, covering the backup and the internal
    programming) and of the rollback pattern, each checking that the next
    boot resumes the pattern and ends on the image the journal names;
    NRST rollback of an unconfirmed upload; the erased-app hold read from
    the LED; the loader's 3-fault and 3-hang holds. A qualification run
    checks the new lines (an NRST pulse resets the uptime, the LED read
    follows the heartbeat).
  - Still manual: a real power cut (no switch on the bench; an NRST mid-copy
    exercises the same journal resume but not a brown-out mid-write), K1
    and BOOT0 recovery, and the rest of M9a step 7.
  - Gate: `ci:full`, `fixture` and `native`, and one H723 HIL run with the
    new cases.

- **Scope:**
  - The bootloader (D-42): install, rollback and boot counting, with its
    pure part a shared library with native tests (also for aux Phase 10).
  - The NOR staging and previous-image slots, and the bootloader state
    records, at the offsets in M7b's NOR map (`memory_map.json`, D-108).
    The loader reuses M7b's `firmware/platforms/stm32/nor/` and
    `octospi/` drivers (D-107).
  - The STM32 OTA backend, and `fw-h723-package` with `package_fw.py` per
    target.
  - The runner and `bench_fw.py` updating over OTA.
- **Gate:** CI with `ci:full`, and `fw-h723-package` once locally on
  Windows (a new check). On the bench:
  OTA, CONFIRM, rollback after an unconfirmed boot, an interrupted
  transfer, a power cut during an install (it resumes at the next boot,
  D-71), and DFU recovery from an erased app.
- **Depends on:** M7. Parallel with M8 if the bench allows.
- **Notes from earlier phases:**
  - From M7c: reuse `src/app_descriptor.cpp`,
    `tools/stamp_h723_descriptor.py` and handoff v5's crash SHA tracking,
    and replace `ota_stm32.cpp`'s capacity-0 stub with the NOR slots. The
    second flash variant and the blank-NOR first-format checks are still
    M9's.
  - From M6/M7: add an RW MPU flash window with cache maintenance when
    programming flash, a flash image CRC and a fault handler for flash ECC
    errors during app validation, and support for hardware-IWDG boards
    (`IWDG1_SW = 0`).
  - From M6/M7: the app must never jump directly to `kRomDfuBase` (a running
    software `IWDG1` can't be stopped without a reset and resets ROM DFU
    after ~4 s). Set the `HandoffBlock` DFU request, flush ECC and call
    `NVIC_SystemReset()`, so only the sector-0 loader calls
    `stm32_cm7::jumpToVectorTable(kRomDfuBase)`.
  - Aux Phase 10 also needs a bootloader. Its pure part (image checks, slot
    state machine) is shared (D-42); whichever phase comes first writes it.

## M10 — STM32 TIM drivers and types on the H723

Split into two sub-phases (D-155). The roadmap's in-firmware measurement is
dropped: the RP2350 fixture measures the outputs in M10b.

- [M10a](phase-m10a.md): the TIM driver, the `pwm_dir`, `quadrature` and
  `servo_pwm` backends, native register-shim tests, H723 bare cases on
  declared unconnected pins (device signals only), and the standing-approval
  qualification. Gate: `fw-h723`, `native`, `gen`, `hil-unit`; two bare
  runs under per-run approval, then the approval wording.
- [M10b](phase-m10b.md): the H723 fixture harness. Depends on M10a.
  - Fixture Protocol v4 (ask first, D-149's rule): H723 capture channels and
    quadrature on two H723 lines, on the free Pico pins (`GP4`, `5`, `11`,
    `14`, `15`, `27`, `28`) and the free `pio2` state machines. Update
    `fixture/docs/protocol.md`, `fixture/common/`,
    `host/test/bench/fixture.py` and the golden tests together.
  - The harness wiring through 330 Ω, its qualification (like HIL C2b), and
    the H723 inventory's fixture roles.
  - Measured cases, with the pass criteria of
    [HIL C2a](../hil_automation/phase-c2a.md): PWM frequency and duty, DIR
    level and the reversal rule, servo period and pulse, one motor's force
    holding while another on the same timer releases, DISARM to safe, exact
    encoder counts across the 16-bit extension, and glitch rejection with the
    capped filter (D-156).
  - M8's deferred [H723 fixture-timed checks](../hardware-checklist.md#m8-two-board-hil-qualification).
  - Gate: `ci:full`, `fixture`, `native`, `hil-unit`, and one H723 HIL run
    with the new cases.

- **Scope:** `firmware/platforms/stm32/tim/` (PWM, encoder mode, servo
  pulses), written to also serve the F411 aux (D-6). Whichever of M10 and
  aux Phase 9 comes first writes it; the other builds on it. Then the
  `pwm_dir`,
  `quadrature` and `servo_pwm` backends with explicit units. TIM5 is the
  H723's system clock and is board-reserved (D-109, D-110); TIM6 is free.
  - Shared timers with the interrupt-masked force (D-67), and the reworded
    rule in `firmware/components/CLAUDE.md` and the motor READMEs. Verify
    in RM0468 that OCxM isn't preloaded on general-purpose timers.
  - The H723's qualification for the standing pin approval: its first TIM
    runs under per-run approval, then the wording in `docs/bench.md` and
    the root `CLAUDE.md` (D-55, D-74).
- **Gate:** `fw-h723`, `native`, and `aux-f411` if it exists. On the bench
  (declared unconnected pins, unloaded): the bare cases and the
  qualification runs (M10a). On the fixture: PWM and DIR levels and
  frequency, servo pulses, one motor's force holding while another on the
  same timer releases, and the encoder (M10b). The fixture harness is wired:
  each run asks first until it is qualified.
- **Depends on:** M7, and M8's inventory entry.
- **Notes from earlier phases:**
  - From M8: use the board selection and lock contract in `tools/hil.py`,
    and review the WeAct's physically unconnected pins before qualifying
    its outputs. Harness v1 stays wired to the S3. See the
    [M8 bench follow-ups](../hardware-checklist.md#m8-two-board-hil-qualification).
  - From M7c: 32 FreeRTOS priorities (loops 1..20 one to one), about
    58 KiB factory and 55 KiB 3-mock heap headroom, and at least 2,276 B
    free on every task stack.
  - From M9c: Fixture Protocol v3 has the H723 NRST (`GP22`) and LED
    (`GP26`) only; capture stays on `GP6`–`8` and quadrature on `GP9`/`10`,
    wired to the S3. M10b adds the H723's measuring lines.
  - From M10a: the bare cases check the modules' own `forced` signals only, and
    arm and disarm both outputs together. That one channel's force leaves the
    other's output mode alone is covered only by the native register test, so
    measure one output held forced while its timer neighbour releases. An
    encoder filter of N samples guarantees N − 1 sample periods (D-156,
    corrected): test glitch rejection just under `applied_ns`, and the
    3.73 µs cap.
  - Aux Phase 9's F411 timers use the same TIM driver (D-6). The force
    contract to keep is in
    `firmware/platforms/esp_idf/motor_hal/include/esp_motor.hpp`
    (`forceLow()` holds whatever `write()` does, register writes only, no
    lock), now with shared timers (D-67).

## M11 — H723 buses

The agreed plan is [phase-m11.md](phase-m11.md): one phase in two sessions,
code in a cloud session and the bench on Tarun's PC (D-163–D-168).

- **Scope:** `bus.i2c`, `imu.bno055`, `bus.spi` and `link.aux` on the
  H723, with an S3 aux devkit on SPI and I2C.
- **Gate:** `fw-h723`, `native`, `aux-native`. On the bench: BNO055 reads if
  wired, and the aux link cyclic on both buses with the S3 aux. These are
  wired harnesses: each run asks first, and the wiring is approved.
- **Depends on:** M10a.
- **Notes from earlier phases:**
  - From M6/M7: zero or initialise SRAM4 BDMA and unused D2/AXI SRAM
    buffers before DMA or BDMA reads them.
  - From M6/M7b: `PLL1Q` (48 MHz for USB) is also the default kernel clock
    of `SPI1/2/3` and `SDMMC1`, so it caps M11's SPI buses. *Settled in
    M11 planning by D-163: PLL2 at 80 MHz feeds SPI1–5 and USB stays on
    PLL1Q.* The NOR is on OCTOSPI1 (`HCLK3`, D-107); the SPI1 W25Q64 stays
    reserved and unused.

## M12 — Host allocation solver and `config plan`

The [M12 plan and M12a checklist](phase-m12a.md) split the work into
three PRs (D-124–D-132). M12 can run alongside M6–M11.

### M12a — Planning metadata and SDK model

- **Scope.** Generate and ship `planning.json`, load typed configuration
  and allocation requirements, support an override and verify the discovered
  registry and board identities. Keep pin needs off the wire (D-96).
- **Gate.** `gen`, `native`, `host-win`, `fw-s3` and, as available,
  `host-linux`, `installer` and `deb`. Check installed catalogue lookup and
  SDK consumption without a JSON dependency.
- **Depends on** M4 promotion.

### M12b — Allocation solver and diagnostics

See the [M12b checklist](phase-m12b.md).

- **Scope.** Prepare baselines and patches and solve main and aux assignments
  in `libdrivelink` using catalogue v2, `hwcaps::claimsFor` and
  `LayoutChecker`. Combine matching and bounded
  search. Preserve wiring first and explain conflicts and search limits.
- **Gate.** `native`, `host-win` and `host-linux` as available. Check S3,
  WeAct and both aux boards, including exhaustive comparisons on small cases.
- **Depends on** M12a.

### M12c — Configuration and CLI

See the [M12c checklist](phase-m12c.md).

- **Scope.** Add read-only `config plan` for connected and offline use,
  with board selections, baselines, patches, expansion and text and JSON
  reports. Use the M12b SDK to prepare and solve the layout. Only this
  command resolves explicit `auto` fields.
- **Gate.** `native`, `host-win`, `host-linux` as available, `guide` and
  package smoke tests. Verify resolved files with the existing commands.
- **Depends on** M12b.

## M13 — GUI pin pickers and auto-assign

See the [M13 checklist](phase-m13.md).

- **Scope:** capability-filtered pin and unit pickers in the layout editor,
  and auto-assign with fixed choices locked. Unit params show peripheral
  names (MCPWM n, PCNT n, LEDC n, TIMn, I2Cn, SPIn) from the type needs M12
  brings; since M4b1 the editor shows the unit number, or "No unit".
- **Gate:** `host-win` (GUI tests and screenshots), `guide` if the guide
  shows them.
- **Depends on:** M12c.
- **Notes from earlier phases:**
  - From M12c: revisit live aux identity verification. The CLI falls back
    to a declared board with an unverified warning; a read-only identity
    source is needed before a live identity can replace the declaration.
    M13 kept the declaration with an unverified warning in the GUI too
    (D-147). Live identity still waits for a read-only identity source.

## M14 — H723 UART host link

The agreed plan is [phase-m14.md](phase-m14.md): one phase in two parts on
Tarun's PC, code then bench (D-169–D-175).

- **Scope:** an STM32 UART transport on the link seam, the board YAML's
  UART link option, the link settings applying on that board, the
  transport as a saved link setting with K1 recovery, and the Pi UART
  deployment check (deferred to the hardware checklist: no Pi on the bench).
- **Gate:** `fw-h723`, `native`, `host-win`. On the bench: the link over
  COM3's CH343 with the main S3 held in reset (D-174).
- **Depends on:** M7.
