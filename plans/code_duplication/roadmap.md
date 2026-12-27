# Code duplication — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

The reduction phases X2 to X9b were agreed while planning X2, from the
first deep run on `main` (run 50289610627 on `01d386d`, tracking issue
[#315](https://github.com/drivelinkorg/drivelink_v2/issues/315); D-16,
D-32). Each owns an area, and the groups it owns follow the ownership rule
in design §11 (D-33).

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from its section here, in
that phase's own PR. Every phase has a Part 1 (cloud) and a Part 2 (the
user's PC) (D-15, [workflow](workflow.md#parts)).

---

## X1a — The tool and the PR gate

**Plan:** [phase-x1a.md](phase-x1a.md).

**Scope:**
- Settle the X1a facts in design §12 with a run on this repo, and pick
  the minimum size with the user (D-22).
- jscpd 5.4.4: the pin, the `setup_linux.sh dup` profile (pipx), the
  `workspace.py` item and the doctor line (D-19).
- `tools/dup/`: `jscpd.json`, `components.yaml`, `README.md`, and the
  first `baseline.yaml` with today's copies as `existing` (D-18, D-20).
- `tools/dup.py`:
  - the `gate`, `nightly` and `deep` levels;
  - matching against the baseline (known, out of date, new, grown,
    stale);
  - the `update` and `accept` commands;
  - the agent text, `dup-report.json` and the Markdown summary (D-21).
- The `dup` validate check and its own CI job, with the SARIF upload and
  the job summary.
- `docs/development.md`: the gate, the commands and the
  acceptable-duplication policy.
- The PR's Handoff holds the first report per component.

**Part 1 (cloud):** steps 1–9 of the plan, checked on Linux.

**Part 2 (PC):**
- install and run doctor on Windows and in WSL;
- the one-time Windows run of `dup`;
- identical baselines on Windows and Linux;
- a manual proof of the gate's outcomes.

**Depends on:** Plan.

**Gate:** `ci:full` (a new check, a new CI job, setup changes). The
Windows run in Part 2. No bench.

---

## X1b — Scheduled runs, tracking issue, MCP and skills

**Plan:** [phase-x1b.md](phase-x1b.md).

**Scope:**
- Settle the X1b facts in design §12, and tune the near-miss and semantic
  settings with the user (D-29).
- `tools/dup.py`: the tuned `nightly` and `deep` presets, the model
  download (D-28), jscpd's HTML report for those levels, co-change counts
  (D-30), priority scores (D-31), the tracking-issue text (D-27), and the
  `mcp` and `jscpd` subcommands (D-25).
- `.github/workflows/dup.yml` (design §8): nightly and weekly on `main`,
  `workflow_dispatch`, and pull requests changing the duplication tooling
  (D-26); the model cache; artifacts and job summaries; the tracking-issue
  update on `main` and a printed dry run elsewhere.
- The MCP server in `.mcp.json` and in every other agent's project-level
  MCP file (D-25).
- All five jscpd skills, adapted, in `.claude/skills/` with
  `.agents/skills/` stubs and jscpd's licence (D-24).
- `docs/agent-workflow.md` and `/review-pr`: agents act on duplication only
  when CI flags it in their task; review reports new and newly accepted
  copies.
- `docs/development.md`: the scheduled levels, the tracking issue, how to
  dispatch a run, the MCP server and the passthrough.

**Part 1 (cloud):** steps 1–9 of the plan, checked on Linux and by the
`dup.yml` run on the PR.

**Part 2 (PC):**
- `python tools/dup.py nightly` and `deep` once on Windows, the deep one
  downloading the model;
- the MCP server and a skill tried in a local Claude Code session;
- after merge, one dispatch on `main` that creates the tracking issue.

**Depends on:** X1a.

**Gate:** the PR's affected jobs, the `dup.yml` run on the PR, and the
Part 2 runs. No `ci:full`, no bench.

---

## Every reduction phase

These apply to X2 to X9b, on top of design §11 and the workflow's Extra
rules:
- **Done means no `existing` left** (D-32): every baseline group the phase
  owns is removed, made smaller, or given a real category (design §6) and
  its reason. The gate's summary shows the `existing` count falling.
- **Reported groups** (D-34): every near-miss or semantic group the phase
  owns that scores 5 or more in the latest deep report is reduced, or the
  PR says why not.
- **Ownership** (D-33, design §11): a group belongs to the earliest phase
  among the areas of its non-test copies. A group of test copies only
  goes with a component's phase when every copy is in that component's
  own tests; otherwise to X9a or X9b. A phase reads the groups it owns
  from the latest deep report's `dup-report.json`.
- **Open PRs**: a phase leaves a group with a copy in files an open PR of
  another initiative is changing to the next phase owning that area, and
  says so in its PR.
- **Parts** (D-15): Part 1 runs in a cloud session and needs nothing from
  the user's PC. Part 2 exists only when the phase needs the PC: a Windows
  run, a firmware size not measurable in the cloud, or the bench.

---

## X2 — Host wire and library

**Plan:** [phase-x2.md](phase-x2.md).

**Area:** `protocol/`, `host/libdrivelink/`, `host/agent/`.

**Scope:**
- `tools/dup.py deep` says why the trend is missing (found while planning:
  on Windows jscpd's `--history` can't check out commits holding
  `guide/src/content/docs/concepts/aux.mdx`, a reserved name).
- The groups it owns: about 124 inside the area (81 with production
  copies) and about 25 shared with other areas; the drift groups in
  `agent_wire.cpp` and `crc.cpp`.
- `protocol/` is compiled into every firmware: its reductions keep the
  wire bytes and show the firmware sizes before and after (D-35).

**Part 1 (cloud):** steps 1–8 of the plan.

**Part 2 (PC):** the ESP32-S3 sizes if the cloud couldn't measure them,
the bench smoke (D-35), and the deep run on Windows.

**Depends on:** X1b.

**Gate:** the affected checks; the size table and the bench steps by hand.

---

## X3 — Firmware components

**Plan:** [phase-x3.md](phase-x3.md).

**Area:** `firmware/components/*/` except `core_os/` (`core`, `mod_motor`,
`mod_servo`, `mod_aux_link`, `diag`, `fw_update`, `link`, `mod_bus`, the
other modules). About 120 groups. X4 owns the reset-line adapters (D-37).

**Scope:** the `openLocal` and logic shells of `pwm_dir.cpp`,
`quadrature.cpp` and `servo_pwm.cpp`; `mod_aux_link`'s
`aux_controller.cpp` against `mod_motor`'s `controller.cpp`; the
`aux_types.cpp` drift (0.90); the remaining `existing` entries.

**Part 1 (cloud):** the reductions, native tests, and the H723 sizes
(`setup_linux.sh arm`).

**Part 2 (PC):** the ESP32-S3 sizes if not measured in the cloud, and the
bare-board checks of the modules whose behaviour it could change
(docs/bench.md).

**Depends on:** X1b. Can run alongside X2 and X6. Copies in
`aux_controller/` wait for aux 9b (#313) to merge.

**Gate:** the affected checks; sizes and bench in Part 2.

---

## X4 — Board seams

**Plan:** [phase-x4.md](phase-x4.md).

**Area:** `firmware/components/core_os/`, `firmware/platforms/esp_idf/`,
`firmware/targets/esp32s3/`, and `aux_controller/` outside its tests.

**Scope:** the highest-scoring groups of the first deep run:
- `core_os`'s periodic task and task timer, repeated in the native,
  `esp_idf` and `stm32` backends;
- the `servo_hw` and `reset_line` module adapters;
- the UART transports;
- the targets' `app_descriptor.cpp`;
- groups shared by `platforms/esp_idf` and `platforms/stm32`, which X4
  owns as the earlier phase;
- every motor, servo and reset-line module adapter group, the STM32-only
  motor ~ servo group included (D-46);
- aux 9c's (#331) `runtime/stm32` and F411 target code, which X4 branches
  on (D-45).

**Part 1 (cloud):** the reductions, native tests, and the S3, H723, S3 aux
and F411 image sizes.

**Part 2 (PC):** the bare-board checks of the ESP32-S3 and the H723, and
the wired aux cases with the S3 aux and the F411 aux (D-49).

**Depends on:** aux 9a (#312) and 9b (#313) merged; aux 9c (#331), whose
head the branch starts from, with its PR into `aux_controller-phase-9c`
until #331 merges (D-45).

**Gate:** the affected checks; sizes and bench in Part 2.

**Notes from earlier phases:**
- From X7 planning (D-44): X4 also owns two `existing` groups in
  `tools/bench_fw.py`, at 349-359 ~ 469-479 and 611-615 ~ 860-864 on
  `e55c552c`. Aux 9a (#312) changes those lines, so reduce or categorize
  them once it has merged.

---

## X5 — STM32 platform and the H723 target

**Plan:** [phase-x5.md](phase-x5.md).

**Area:** `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`. 86
`existing` groups on `74691afc`. The F411 aux app and its two bootloader
images build many of the platform's parts too (`boot`, `flash`, `cortex_m`,
`gpio`, `iwdg`, `tim`, `usb`, `module_adapters`), so a change there reaches
the H723 and the F411 (D-51).

**Scope:** the transfer and interrupt scaffolding shared by the I2C, SPI
and USART drivers, and the target's own repeats. Hardware-mandated
register sequences get that category (design §6). Two items from areas whose
phase has merged (D-52):
- the I2C master groups across `platforms/esp_idf/bus_master_idf`,
  `platforms/stm32/bus_master`, vdev's `i2c_master_sim.cpp` and the native
  `fake_bus_master.cpp`, which score 12 and 10 in the deep run on `74691afc`.
  The native fake and the simulator may stay independent implementations, with
  the reason;
- the decoder pairs in `protocol/src/aux_link/cyclic.cpp`, kept for a flash
  cost measured at `-Og`. Measure the shared templates again at `-Os`
  ([#450](https://github.com/drivelinkorg/drivelink_v2/issues/450)), and share
  them if no image grows.

**Part 1 (cloud):** the reductions, native tests, and the sizes before and
after of the H723 app and loader and the F411 app and both bootloaders; the
S3 and S3 aux images too when the I2C master or decoder code changes.

**Part 2 (PC):** the H723 bare-board checks of the drivers it touches; the
F411 aux checks on the H723 (`bare`, `steady`, and `boot`, `hold` and `update`
when `boot`, `flash` or `cortex_m` changes) when a part the F411 builds
changes; the ESP32-S3 bare-board I2C checks when its I2C master changes.

**Depends on:** X4 (merged).

**Gate:** the affected checks; bench in Part 2.

**Notes from earlier phases:**
- From X9a: the I2C, SPI and USART driver tests share their interrupt model and
  hooked registers (`firmware/test/native/tests/stm32_irq_shim.hpp`); each shim
  keeps its register layout. A driver scaffold shared by the three can be tested
  on that header. The group `fake_bus_master.cpp` ~ `bus_master/src/i2c.cpp` is
  still `existing` and X5's.
- From X4 planning (D-46): X4 takes the STM32-only `motor_hw_stm32.cpp` ~
  `servo_hw_stm32.cpp` group with the other module adapters. X4's shared
  open-or-null helper and FreeRTOS `core_os` pieces
  (`core_os/backend/freertos/`) are there for X5's own STM32 groups.
- From X4 Part 1 (#332): the shared pieces are in place. `core_os::openOrNull()`
  (`core_os/hardware_open.hpp`), `core_os::NonCopyable`, the periodic
  argument checks (`core_os/detail/periodic_checks.hpp`), `FixedTasks` and the
  fixed-task rows, `PeriodicTask`'s lifecycle and accessors and the diag sink
  (`core_os/backend/freertos/src/`), and the shared FreeRTOS `sleepMs()` in
  `bus_master/backend/freertos/`. The STM32 `PeriodicTask` start, `setPeriod`,
  stop and tick loop stay per backend (D-47). X5 owns 86 `existing` groups on
  the X4 branch, mostly in the H723's `clocks.cpp`, `stm32_boot`'s clock plan
  and hand-off, and the I2C v2, SPI H7 and USART drivers.

---

## X6 — GUI

**Plan:** [phase-x6.md](phase-x6.md).

**Area:** `host/gui/`, its tests included. `host/gui/tests/` moved here
from X9b by D-33, as X2 took `protocol/test/` and `host/agent/test/`
(D-39).

**Scope:** the backend's `connection_*.cpp`, `*_view.cpp`,
`device_models.cpp` and `remote_model.cpp`; the list-model row classes
and the subscription-slot lifecycle shared, rules unchanged (D-39); the
QML repeats (plot panels in `TunePage.qml`, checkbox styles, popovers);
style and theme; the GUI tests' shared setup. A before/after pixel diff of
every scenario screenshot shows the GUI looks the same (D-40).

**Part 1 (cloud):** everything; the host checks run on Linux and CI's
MinGW job.

**Part 2 (PC):** none (D-40).

**Depends on:** X1b. Can run alongside X2 and X3.

**Gate:** the affected checks; the pixel diff by hand.

---

## X7 — Host tools, generators and the guide's entries

**Plan:** [phase-x7.md](phase-x7.md).

**Area:** `host/ros/`, `host/cli/`, `host/vdev/`, `host/config_yaml/`,
`hwcaps/`, `tools/` outside its tests, and `guide/`.

**Scope:**
- `tools/gen/gen.py` and `tools/hwcaps/gen.py` are one generator driver
  written twice. It moves to a shared `tools/genlib/` package (D-42);
- the hwcaps C++ lookup loops, which are compiled into every firmware
  (D-43);
- the guide's components: X7 makes these edits itself, and the rendered
  HTML stays identical (D-41);
- the remaining `existing` entries of the area, apart from the two
  `tools/bench_fw.py` groups, which go to X4 (D-44).

**Part 1 (cloud):** the reductions and tests, the guide HTML diff, and the
image sizes (ESP32-S3, the S3 aux and the H723) before and after.

**Part 2 (PC):** the unloaded layout bench cases if `hwcaps/` sources
changed, and a Windows `doctor.py` run if the Windows setup or doctor code
changed.

**Depends on:** X2 (vdev and agent groups it owns). Coordinate `tools/`
with HIL D and E.

**Gate:** the affected checks; the guide diff, the sizes and Part 2 by
hand.

---

## X8 — HIL fixture

**Plan:** [phase-x8.md](phase-x8.md).

**Area:** `fixture/`.

**Part 1 (cloud):** the reductions and the fixture build.

**Part 2 (PC):** the fixture's HIL checks on the bench.

**Depends on:** X1b. It doesn't wait for HIL D and E (D-50): they add the
emulators and the bus tap on top of the reduced fixture code. If one of them
has an open PR when X8 starts, the open-PR rule above applies.

**Gate:** the affected checks; bench in Part 2.

---

## X9a — Firmware and aux tests

**Plan:** [phase-x9a.md](phase-x9a.md).

**Area:** `firmware/test/`, `aux_controller/test/`. 228 `existing` groups on
`74691afc`.

**Scope:** shared test support for the repeated arrange blocks, and test
arrange categories (design §6) for what reads better inline.

**Part 1 (cloud):** everything.

**Part 2 (PC):** the one-time Windows native and aux native runs if test
support moves.

**Depends on:** X3 and X4 (merged). Best run after X5: the STM32 driver tests
it cleans up are what checks X5's reductions, and both phases change
`tools/dup/baseline.yaml`.

**Gate:** the affected checks.

**Notes from earlier phases:**
- From imu_i2c, whose I1 to I7 have merged: `mod_imu_bno055` is now
  `mod_imu_i2c`, the register models are in `firmware/components/i2c_sim/`, and
  the IMU tests are split over `test_imu_*.cpp` and `test_i2c_*.cpp`.
- From X4 Part 1 (#332): the module adapters now open through
  `core_os::openOrNull()`, and what remains of the motor, servo and aux seam
  groups is the native fakes (`fake_motor_hw.cpp`, `fake_servo_hw.cpp`, the aux test
  support's `fake_seams.cpp`) repeating the adapter shapes; those groups are X9a's. X4 added
  `test_module_catalog.cpp`, `protocol/test/test_app_descriptor.cpp` and new
  cases in `test_core_os.cpp`.

---

## X9b — Host and tool tests; the gate refuses `existing`

**Plan:** [phase-x9b.md](phase-x9b.md).

**Area:** `host/test/`, `tools/tests/`, the other test folders no earlier
phase owns. 212 `existing` groups on `74691afc`: 170 of its own and the 42
test-only groups X7 left out of its count (D-53), in
`host/ros/drivelink_hardware/test/`, `hwcaps/test/`, `tools/gen/tests/`,
`tools/hwcaps/tests/` and `guide/tests/`. `host/gui/tests/` went to X6 (D-39); a
group of test copies spanning `host/gui/tests/` and other test folders
stays here.

**Scope:**
- as X9a, for the host side;
- once no `existing` entry is left, `tools/dup.py` refuses `existing`:
  the gate fails on any such entry (D-32).

**Part 1:** everything but the bench. The one-time Windows run of the changed `dup`
check is part of it when the session runs on the PC.

**Part 2 (bench):** the `fixture` suites of the ESP32-S3 and the H723 (D-66).

**Depends on:** every other reduction phase. It doesn't wait for HIL D and E
(D-50).

**Gate:** the affected checks; the bench runs in Part 2.
