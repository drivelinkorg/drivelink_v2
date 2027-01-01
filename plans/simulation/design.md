# Simulation — Design

What this initiative is for (§1 to §5), how the audit worked (§6, §7) and what gets built (§8 to §16).
The audit is finished: [audit.md](audit.md) is its report, and its option and finding numbers are used here.
Decisions are cited as `D-n` ([decisions.md](decisions.md)).

## 1. Goal

Hardware testing is the biggest bottleneck in DriveLink's development. The goal is to
**let as many firmware PRs as possible merge without a bench run** (D-1), without losing quality,
reliability or safety.

Further goals:

1. More capable, reliable and maintainable simulation.
2. As much meaningful parity between virtual and physical devices as pays off.
3. A structure that takes new mains, auxes and modules without copies (D-12).
4. Better use by CI, AI agents and the user on the PC (D-6).
5. Little duplication between production code, simulation and tests.

## 2. Scope

**In scope:** vdev, `i2c_sim`, `mod_mock`, the simulated aux controllers and their plant, the
native backends, the native fakes of firmware and aux, the vdev and native tests, the tools that
start them, and external emulators and simulators. ESP32-S3 and STM32H723 mains, ESP32-S3 and STM32F411
auxes.

**Out of scope:**

- Hardware runs of any kind, and changes that need hardware qualification beyond D-4.
- Edits to boot, update and safety code (D-4), and changes to their bench rule (D-3) beyond
  D-24 and D-25.
- The runner, the fixture and ST-Link: `hw_tests` and `hil_automation` own them (D-2).
- A simulator for end users (D-6), paid or cloud tools (D-9).
- Changes to the wire or a safety rule. If the audit finds a reason for one, it asks.

## 3. Where we start

Facts known when the initiative was planned. The audit checks and extends them.

| Fact | Source |
|---|---|
| vdev runs the real core, controller, servo, I2C, IMU and aux link modules on native backends, under both main-board profiles | [vdev](../../host/vdev/README.md) |
| vdev doesn't register `actuator.pwm_dir`, `feedback.quadrature` or `bus.spi`, and can't show image execution, flash timing, power loss or a watchdog reset | [vdev limits](../../host/vdev/README.md#limits) |
| 149 runner reports from 2026-12-08 to 2026-12-27: 24.2 h, 23 % of it in runs that gave no pass. Main boards on one PC only: the 119 reports of wired aux runs hold no times | [performance audit](../hw_tests/performance-audit.md) |
| Ten sampled PRs waited 2 to 40 h between the end of the software part and the bench result | [performance audit](../hw_tests/performance-audit.md#waiting-for-people) |
| 10 case bodies run both on vdev and on the bench | [redundancy audit](../hw_tests/redundancy-audit.md), R-07 |
| Median CI run of a PR about 10 min, over 66 successful runs (maximum 37) | [performance audit](../hw_tests/performance-audit.md#local-against-ci) |
| The agent docs, plans and decision logs name no evaluation of an MCU emulator | Search for QEMU, Renode and Wokwi, 2026-12-28 |

## 4. Measures

SIM1a sets the exact counting rules and the baseline, so that the same count can be repeated later.

| Measure | Role | Meaning |
|---|---|---|
| PRs without a bench run | **Main** (D-1) | Merged PRs that change device firmware and needed no bench run, as a share of all merged PRs that change device firmware. A PR with a deferred or skipped bench check doesn't count as one that needed none; these PRs are shown in a column of their own |
| Bench length | **Second main** (D-27) | Of the PRs that still need the bench: the minutes of the runs that the rule selects, and the wired sessions. Baseline for the minutes: a median of 29 for a complete run (*estimate*, [§13](#13-targets-and-limits); the audit's 20 also counts runs that stopped early) |
| Wait for the bench | Secondary | Time from the last software change or green CI to the recorded bench result |
| Bench time | Secondary | Hours of runs each week, by board and suite, with runs that gave no pass. Wired aux runs: a marked estimate, or "not measurable" |
| Time at the bench | Secondary | Visits of the user: wiring, buttons, attended cases. Estimated where nothing is recorded |
| Open deferred checks | **Guard** | Number in `plans/hardware-checks`, by what they need. Those that this initiative adds are counted apart |
| Escaped defects | **Guard** | Defects in an area that no longer needs a bench run for each PR, whoever finds them: a bench run, a later test or use. Shown with the date and commit of the last full bench run, since no run means no findings. Each is examined |
| CI time | **Guard** | Of PRs that change device firmware: the median, within D-10, and the 90th percentile |

The targets and limits are in [§13](#13-targets-and-limits). With the present safety list the
main measure can't pass about half ([audit §4](audit.md#4-how-far-the-main-measure-can-go)). A better main measure doesn't count as success if a guard exceeds
its limit.

## 5. Evidence bar

A hardware case is replaced or reduced, in frequency or in scope, only with both proofs (D-5):

1. **Fault proof.** For each behavior that the case checks and software takes over, a fault is
   injected and the software test fails. The fault goes into the production code that both tests
   run, not into a fake or a model.
2. **History.** The software test would have caught each past defect that the hardware case found in
   that behavior. A defect that it would have missed means that the behavior stays on hardware. Where
   no defect is recorded, the reason why none applies is written down.

"Never failed" is weak evidence: most hardware runs tested changes that had already passed CI
([limits of the `hw_tests` audit](../hw_tests/README.md#limitations)).

**An area** loses its bench run for each PR only when every case selected for it is replaced or
reduced out of the PR part, the user has agreed (D-3), and the full bench run on `main` is defined and
has passed once.

**Split areas** (D-26). The portable part of an area may leave alone. Portable means `firmware/components/`
without its `backend/` folders, `protocol/`, `hwcaps/`, `aux_controller/common/` and the vendored
filter. Hardware cases that test real pins, wires, clocks or stacks then don't hold it back: they run for
the platform part and in the full bench run. The cases about its own behavior still need both proofs.

**Unchanged code** (D-25). A PR whose machine code is equal in every affected image needs no bench run,
whatever files it touches. It shows the result of
[`tools/compare_code.py`](../../docs/development.md#comparing-firmware-code-toolscompare_codepy) and changes no linker
script, link option or section flag.

The bench rule in the root `CLAUDE.md` stays as it is until SIM10 writes these into it ([§11](#11-the-new-bench-rule)).

The audit judges whether a case **could** meet the bar. The proofs themselves are part of the
implementation.

## 6. Audit method

### Classes

Every hardware case and every open hardware check gets one class:

| Class | Meaning |
|---|---|
| Replace | A software test could give the same verdict. The hardware case could go |
| Reduce | Software could cover the behavior. The hardware case runs less often, or a smaller part of it stays |
| Keep | It needs hardware |

- Each row has a confidence (high, medium, low) and says what the simulation lacks today.
- **Keep** needs one of these reasons, with evidence: silicon or peripheral behavior, real timing,
  electrical or wiring, flash and power loss, generated code or SDK, physical plant or sensor, a
  person's judgment.
- **Boot, update and safety** (D-3, D-15). A PR that changes such code keeps its bench run, except as D-24 and D-25 say. The cases
  are never classed Replace. Where software can give the same verdict, the class is Reduce: the case
  leaves the PR part of the other areas once it meets the evidence bar, and stays in the PRs that change
  such code and in the full bench run. The [list of paths and cases](audit-hardware-tests.md#3-boot-update-and-safety)
  is confirmed with two changes (D-24): `diag_table.cpp` and the `disarms` and `blocks_arm` flags in
  `protocol/defs/` belong to it, and lines in a target's `main.cpp` or build file that only register modules or hand
  over board data don't count.

### Labels

Statements carry the labels of the [`hw_tests` audit](../hw_tests/README.md#evidence-labels):
verified, documentation-only, inferred, hypothesis, estimate. The report keeps verified findings,
assumptions, limits and opportunities apart.

### Trials

- A trial answers one question written down first, such as "does the unmodified S3 image reach its
  first status frame?".
- It ends when the question is answered or after about two hours of work. "Not answered in the
  time" is a result.
- It records tool version, checksum, commands, image commit, outcome and run time.
- A tool's documentation is read first. Trials go to the tools that could change a decision.

### Reproducible numbers

A number names its source, its window and the command or rule behind it. Small scripts that count
something appear in the evidence document. They aren't merged as tools.

## 7. Deliverables

| Phase | File | Content |
|---|---|---|
| SIM1a | `audit-hardware-tests.md` | Classes, history of defects and runs, baselines |
| SIM1b | `audit-simulation.md`, `audit-simulation-parity.md` | Architecture map, quality, gaps; the parity matrix |
| SIM1c | `audit-external-tools.md` | Candidates, trials, fit for each controller family |
| SIM1d | `audit.md` | The report: a few pages with findings, numbers, options and recommendations (D-14) |
| SIM2 | `design.md`, `roadmap.md`, `status.md` | Architecture, bench rule, targets, phases, acceptance criteria |

The audit files are frozen.

## 8. Left open for SIM2

The audit left these points to SIM2. All are settled, or named with the phase that settles them:

| Topic | Answer |
|---|---|
| Targets for the main measure and the bench length, limits for the guards | [§13](#13-targets-and-limits), D-39 |
| Which areas and portable parts lose the bench run, in which order | [§11](#11-the-new-bench-rule), D-42 |
| Whether the component lists in the targets' build files count as portable code | Yes, names only: D-38 |
| How a fault proof is made, stored and repeated | [§10](#10-fault-catalog), D-36 |
| How the new rule reads, and which phase writes it | [§11](#11-the-new-bench-rule); SIM10 |
| The full bench run on `main` | [§12](#12-full-bench-run-on-main), D-40, D-41; SIM10 |
| The phase that closes the checks deferred under D-4 | SIM10 and every later full bench run. The plan needs no firmware edit ([§9](#9-architecture)) |
| How vdev gets the device's link without an edit to `core_link.cpp` | [§9](#the-devices-own-link-and-reporter), D-34; SIM4a |
| When Renode's phase comes, and what decides go or no-go | SIM14, D-37. It is a go: D-107 |

## 9. Architecture

### Principle

**One production core below every test. What differs is injected below its seams.** The simulation holds only
three kinds of code: backends of the operating system, models behind the hardware seams, and fault injectors.
It never repeats what a device source does. Where a device source can't be compiled for the PC, the real image runs
in an emulator.

| Level | Runs | Judges |
|---|---|---|
| Native tests | Production sources, stepped by hand | Logic, exact order and timing on a simulated clock |
| vdev | Core, link, reporter and modules over models, through the real host software | Whole behavior over the wire, for both board profiles |
| QEMU (S3), Renode (H723) | The unmodified image | Boot, storage, OTA and crash paths of the real platform code |
| Bench | The board | Pins, wires, clocks, flash, stacks |

```mermaid
flowchart TB
  host[CLI, GUI, agent, ROS, HIL cases] --> pipe[TCP or PTY]
  pipe --> inj[Fault injector: lost, late, cut frames]
  inj --> tr[vdev's ByteTransport]
  tr --> link[Link, CoreLink, time responder, Reporter: production]
  link --> core[Core and modules: production]
  core --> seams[Seams: motor, servo, bus, pins, core_os]
  seams --> models[Models with the rules of the chosen board]
  clock[Clock that waits] -.-> link
  clock -.-> core
```

### The device's own link and reporter

D-34, SIM4a and SIM4b. vdev's `Server` and `Peer` lose dispatch, status, events, time answers and diagnostics. What stays
is sockets, options, scenarios and the restart after a reboot.

- **`Link` and `CoreLink`** already run in the native tests. Their transport is an interface (`ByteTransport`), and the
  platform hooks and settings come from outside (`core_link_platform.hpp`). vdev supplies both. TCP gives each client a
  connection of its own, as the H723's USB does; a PTY is a permanent link, as the S3's UART is.
- **`Reporter` and `diag.cpp`** call FreeRTOS directly, with six functions: create, send, peek and receive of a queue, a delay
  and the wait for a notification. A small header in the native build maps them to `rtos_util`. That the three
  sources compile this way was tried on 2026-12-28 (syntax only, not kept). `StoppableTask` has a native backend already. Missing are
  a queue that can be peeked and the notification of the running task. Both go into the header and the native backend, not into the
  shared `rtos_util::Queue`, since that would be a firmware edit.
- **Reboot.** On a device `core_os::reboot()` doesn't return. The native one gets a handler that stops the calling task
  and lets vdev rebuild the core.
- **Bench commands.** `kBenchCrash` is read once as a value, so vdev can set it from `--allow-crash`.
- **Faults.** A scenario such as `drop-arm-reply` acts on frames between socket and `Link`, and reads them with the shared
  codecs. `slow` holds the task that handles commands, not the wire: only then do commands wait in the device's own queue
  and a DISARM overtakes them there. As on a device, status, events and streams then wait too, and diagnostic queries don't. Today it is
  the other way round, so the tests that use `slow` are checked one by one ([#546](https://github.com/drivelinkorg/drivelink_v2/issues/546)).
- **Two sinks from one build** (D-78): each native program links the recording diagnostics sink or the device's. vdev takes the
  device's and clears its state at each boot, since its boots share one process.
- **Boot event** (D-75): lost over TCP, where it would end the first client's open requests.

| Alternative | Why not |
|---|---|
| More native tests of `CoreLink`, vdev keeps its copies | HIL cases on vdev would go on testing a copy, so they couldn't stand for a bench case |
| Both paths behind a switch | Two paths to keep and to test |
| Edit `diag` and `core_link.cpp` to use `rtos_util` | A firmware edit with a deferred bench check. `core_link.cpp` is safety code (D-4) |
| FreeRTOS's POSIX port | No exact order, threads and signals, not on Windows |

### A clock that waits

D-35, SIM5. On the PC's clock a pause of over 100 ms looks to the core like missed ticks, and the monitor disarms.

- **Rule.** Device time follows the PC's time, but never passes the next deadline of a periodic task or timer before
  that body has started. A body that runs lets it go on for a quarter of its period: with a whole one, a
  pause in the middle of a tick looked like a long tick and `bus.spi` reported BusOverloaded. When the PC is late, device time is late too, and the overrun counters stay at 0.
- **Where.** The native backends of `os_base`, `core_os` and `rtos_util`: `nowUs()`, periodic tasks and timers, timed waits. A
  body that busy-waits for the held clock, as an injected stall does (`loop-stall`, BenchStall), is taken out of the rule until it ends, so the monitor still sees it (D-80).
- **Holding.** The loops, the safety monitor and vdev's motor plant hold the time. The command task and the link's threads only use it: a SAVE or `slow` takes longer than a period.
- **After a pause** a small delay is caught up, so that a 1 kHz loop keeps its rate, and the rest is dropped. Else the command watchdog would run out before the host's next command.
- **Not covered.** The host's processes keep the PC's time. A CLI that starts late can still miss the 1 s command
  watchdog, but less often, since vdev's time slows with the PC's load only when vdev itself is late.
- **Native tests** keep their manual stepping. vdev's clock can drift against the PC by the pauses, so clock tests
  allow for that or turn the rule off (`--pc-clock`).

| Alternative | Why not |
|---|---|
| Time stepped by each test | Repeats exactly, but the CLI, GUI, agent and ROS tests would all have to drive it |
| The PC's time with 10 Hz loops | Cases moved from the bench would fail by chance |
| A retry of failed tests in CI | Hides real races |

### Models for both boards

SIM7. vdev registers the list of `module_catalog` plus `bus.sim`, so a type missing from vdev's own list can't hide.

- **`actuator.pwm_dir`, `feedback.quadrature`:** models behind `mod_motor::hw`. Which units exist, which outputs share a timer
  and at which frequency, the longest glitch filter and the error codes follow the board: MCPWM and PCNT, or TIM. The motor is
  the first-order one of `aux_plant`, moved to a shared place, with seeded noise if a test asks for it. The k-th open encoder follows
  the k-th open motor.
- **`bus.spi`:** a model behind the SPI seam that carries exchanges to a simulated aux, so `link.aux` also runs over the real bus module.
  The aux is a real board of `hwcaps` that fits the main (D-63). ROM recovery and updates stay with `bus.sim`.
- **Attached from the start:** motors and SPI auxes, until a scenario unplugs them (D-62).
- **Servo and I2C errors** follow the chosen board as well (SF-04). `bus.sim` keeps its made-up aux board (D-63).
- **IMU sensors** in `i2c_sim` get seeded noise and drift, off by default (SF-14), scaled by one factor on the figures of the datasheets (D-65),
  and the full IMU checks run on vdev as cases of the HIL suite (D-66).
- **Parity case:** the same expected values on vdev and on the bare boards (D-68).
- **Rules, not calls.** A model refuses what the part refuses, with a source for each rule. PR-1 to PR-3 of the audit show why
  a model that only records calls isn't enough.

### Emulators

- **QEMU** (D-28, SIM8): a CI job boots the S3 images that the firmware job has built and runs four existing smoke tests.
  It never judges timing, outputs, buses or the task watchdog.
- **Renode** (SIM14): one use, the H723's loader and update. It found seven of eight planted faults ([result](renode-result.md)), and the user keeps it (D-107).

#### Upkeep of the Renode models

- **Owner:** Tarun (D-108).
- **Same PR:** whoever changes the H723's loader or the drivers it uses updates the models in that PR, where they need it.
- **Where a failure shows:** the check runs each night and isn't required. While its latest run on `main` fails, one issue labelled `nightly-renode` is open.
- **Firmware that uses more of the hardware,** such as another register bit or NOR command, gets "no verdict". The model then gets the behavior from the manual, with one rule that keeps it and one that breaks it.
  No model, rule or scenario is loosened to get a green run.
- **Size:** at most 1,200 lines (D-106), of which 1,197 are used. More needs the user's word, or a smaller model elsewhere.
- **A new Renode release** is taken on purpose, by [moving the pin](../../docs/renode.md#move-the-pin). Nothing updates it by itself.

### What this costs at a new controller (D-12)

A new MCU brings its `hwcaps` data and a rules table for the models. Link, reporter, clock, catalog and catalog tool need
nothing. Its drivers still start on the bench.

### Left out

**Recording and replaying a session** of vdev (audit option 10, D-46). No bench case depends on it, and with the clock that waits two runs
still don't repeat exactly. The rest of option 10 is in SIM3.

## 10. Fault catalog

D-36, SIM6. It makes the first proof of [§5](#5-evidence-bar) repeatable and keeps the second beside it.

**An entry** (YAML, one file for each area) holds:

- an ID (`FC-...`), the behavior in one sentence and the area;
- the fault: file, exact old text, new text. It must match once. Only production sources are allowed, never a model, a
  fake or a test;
- the tests that must fail: native, aux native, host program or HIL case on vdev, all of them (D-51). QEMU follows with SIM8;
- the behaviors of hardware cases it stands for, and past defects or the reason why none applies.

**The case table** beside it lists for each hardware case its area, its behaviors and what stays on hardware (D-52).

**The tool** `tools/faults.py`:

| Command | Does |
|---|---|
| `check` | Every entry is complete and its old text matches once. Part of `validate.py quick` |
| `run IDS`, `--changed` or `--all` | In a copy of the tree: first the named tests without a fault, which must pass. Then for each entry plant, build, run and take back. An entry holds only if its named test fails by an assertion. A build error, a crash of the tool or a timeout doesn't count unless the entry names it |
| `cover AREA` | The behaviors of an area's hardware cases without an entry, and the cases that nobody has broken down yet |

- **In a PR** a job runs the entries whose fault file, test file or own text the PR changes, beside the other jobs. **Each night** all run,
  without hardware, and a failure opens or updates an issue. A PR that changes the tool runs all too (D-54).
- **A fault that survives** fails the PR. Whoever changed the code or the test repairs the proof in that PR, or the
  area leaves the freed list.
- **Boot, update and safety code** may be the place of a planted fault: the edit exists only in the copy.
- **What a proof doesn't say.** It shows that one fault is noticed, not how many are. So each behavior of a case gets its own
  entry, and the review of a proof asks whether the fault is one that could happen.

| Alternative | Why not |
|---|---|
| A proof once in the PR | Nobody notices when a test goes blind |
| Automatic mutation of all code | Thousands of meaningless edits, days of run time, no link to a hardware case |
| Fault switches compiled into production code | Edits to firmware, safety code included |

## 11. The new bench rule

SIM10 writes it, after hw_tests T10a. Until then every firmware PR follows the present rule.

**Table.** An area of T10a's table (hw_tests/D-35) that is free has the key `free` with the date, the
catalog files and the PR of the user's yes. Without the key it keeps its bench run, and `safety = true` marks an area that can never be free. `hil.py` reads it, and selects no case for a free path. It prints which paths were free
and why, so the PR can quote it.

**Order** (D-42):

| Step | Phase | Free after it |
|---|---|---|
| 1 | SIM10 | Portable parts of core services, IMU, wire library and catalog |
| 2 | SIM11 | Portable parts of saved layout, motor and encoder, pins with pin drive, and what the bus modules share. Servo, OS layer, key-value stores, pin tables, host link and the bus modules with the ROM recovery stay on the bench (D-98, D-99, D-101, D-102) |
| 3 | SIM12b | Portable parts of the aux common code and the link module, once hw_tests T10b has the wired cases in the table (D-44) |

**Draft of the wording.** SIM10 wrote it into [docs/development.md](../../docs/development.md#when-a-pr-needs-a-bench-run),
which counts now, and in short into the root `CLAUDE.md`:

> A PR runs the cases that `hil.py` selects for its paths. It needs **no bench run** when each changed firmware file is one of these. A firmware
> file is any file that a build of a main or aux image reads, `vendor/`, `cmake/`, definitions and generated files included.
> 1. A source or definition file with portable code of an area marked `free`, outside the boot, update and safety list.
> 2. An existing build file of a component or target in which only names were added or removed, and each name stands for code under 1.
> 3. A line in a target's `main.cpp` or build file that only registers modules or hands over board data, where the code that it names falls under 1.
> 4. Any file, if `tools/compare_code.py` shows equal code for every affected image and no linker script, link option or section flag changed.
>
> The PR names the files under 2 and 3 and shows the result for 4. The review checks them. A path that the table doesn't know keeps the
> bench run, and so does any doubt.

- **2 covers** a name in a source list, in `add_subdirectory`, in the libraries of `target_link_libraries` or in a component's `REQUIRES`, as in
  the PRs 329 and 335 (D-38, D-43). An option, a definition, a flag, a Kconfig file or a linker setting isn't a name. A new build file isn't covered:
  PR 390 brought one that sets a definition, so it would keep its run.
- **A name on the list keeps the run.** The H723's one build file also lists the loader's sources, `watchdog.cpp` and the IWDG library.
- **3 is narrower than D-24 alone:** registering a driver or safety code isn't free.
- **The list** of boot, update and safety code is [the audit's](audit-hardware-tests.md#3-boot-update-and-safety) with the additions
  of D-24. T10a's table holds the files as paths. The `disarms` and `blocks_arm` flags are lines in `protocol/defs/diag_codes.yaml`, which else is
  portable. So `hil.py` compares them between base and head: a flag that is new, gone or different counts as a change on the list.
- **Vendored code** other than the Fusion filter is platform code. Today `hil.py` selects nothing for FreeRTOS, the ST drivers, TinyUSB, littlefs
  and `cmake/`. The table has to know them before the rule changes.
- **Merging.** A PR without a bench run merges on CI alone. The user can ask for a run on any PR.

## 12. Full bench run on `main`

The safety net of D-3. It is neither scheduled nor a release gate (hw_tests/D-4, hw_tests/D-5).

- **Content:** `run s3 everything` and `run h723 everything` (names of hw_tests T6), with the measured cases on the
  boards that the fixture is wired to. For the wired pair that is on the bench, its traffic and safety cases. Other pairs are
  named as not run. About 1.5 to 2 h of machine time (*estimate*).
- **Due** (D-40): 10 merged PRs that skipped the bench since the last full run, or 14 days after it if at least one did.
- **Where it shows:** a nightly CI job rewrites one open issue with the count, the PRs and "due" or "not due".
  `hil.py list` shows the same. The job finds the last full run from its row in the hardware log, which names the commit.
- **Passed** means that every selected case passed on one commit of `main`, a rerun as the runner allows it included. If a case fails, the run
  isn't a full one: the count goes on, and no further area gets free until the case has passed on a later commit. An area whose own case failed goes back (D-41).
- **After a defect** (D-41): file it, find the PR among those listed, and remove the area's `free` key in the table. It gets free
  again with a fix, a software test, a catalog entry and the user's yes. Two within 30 firmware PRs: the user reviews the rule.
- **First run:** Part 2 of SIM10, before the first area is free. It is the only bench run that the plan needs.

## 13. Targets and limits

Counted by SIM15 with the rules of [§4](#4-measures), over the first 30 firmware PRs merged after SIM11 (D-39).

| Measure | Baseline | Target or limit |
|---|---|---|
| PRs without a bench run | 10 of 53, 19 % | **At least 30 %** |
| Bench length: minutes selected for the other PRs | Median 29, a complete run that passes | **Median at most 15** |
| Bench length: wired sessions | 14 of the 18 PRs that touch aux code ran the bench | Fewer; no target, since the count is small |
| Open deferred checks that this initiative adds | 0 | 0 after each full bench run |
| Escaped defects | 0 | Each sends its area back; the second within 30 PRs brings the review of D-41 |
| CI time, median and 90th percentile | 10.4 and 17.7 min | At most 15.4 and 22.7 min (D-10) |

**Bench length, how it was estimated** ([script](bench-length.md)). For each of the 53 PRs: the cases selected, each with the median of its times in the runner's
reports, plus the median time a passing run needs beside its cases (1.0 min on the S3, 0.9 on the H723, 1.3 more for
the S3's bench image). The audit's median of 20 is lower because it also counts runs that stopped early. The planned
selection takes the audit's [areas](audit-hardware-tests.md#5-areas) with their cases, one smoke test for each board, and splits
the safety list into core safety, S3 update and H723 loader. T10a builds the real table, so these are *estimates*:

| Selection | PRs with a run | Median | 90th percentile |
|---|---|---|---|
| Today, whole suites | 53 | 29 min | 43 min |
| By area (T10a), nothing free | 53 | 11 min | 28 min |
| And portable code free, aux aside (SIM11) | 43 | 13 min | 28 min |
| And names in build files free (SIM11) | 40 | 14 min | 29 min |

- The median rises when short runs disappear. The sum over all PRs falls.
- With the shorter clock cases of hw_tests T8, the new cases of T5 or both, the last row lies between 11 and 15 min. So **the target has
  little margin**, and it depends on T10a more than on this initiative.
- The PRs that are free by their record (D-17) are counted in the main measure, not here.

## 14. Effect of each phase

| Phases | Main measure | Bench length | Other |
|---|---|---|---|
| SIM3, SIM5 | None by themselves | None | Tests that don't fail by chance; board rates in vdev |
| SIM4a, SIM4b | None by themselves | None | The HIL cases on vdev test the device's link; copies go |
| SIM6, SIM9 | Condition for SIM10 | None | Proofs that repeat |
| **SIM10** (with T10a) | 19 to about 25 % | 29 to about 11 min | The new rule and its safety net |
| SIM7, **SIM11** | To 30 to 34 % | About 14 min | Motor and SPI layouts without a board |
| SIM8 | None | Small | Boot, storage, OTA and crash path of the S3 image in CI |
| SIM12a, SIM12b | None in the baseline: no PR there is held back by portable aux code alone | Fewer wired sessions | The old aux script can go |
| SIM13, SIM14 | None | Small | Driver and loader faults found before the bench |

The shares are the scenarios A to C of [audit §4](audit.md#4-how-far-the-main-measure-can-go): 13, 16 and 19 of 53. With PR 390 kept on the bench (D-43)
C is 18, or 34 %. So **the target of 30 % is met by two PRs to spare, or by none without the names in build files.** The judgment calls of D-24 could add one PR more.

**Counted with the tool in SIM11:** 14 of 53 (26 %) with the areas of SIM10, and the same with those of SIM11. The target of 30 % is 16. Five PRs of scenario C keep their run: 404 (`bus_i2c.cpp`, D-102),
326 (it also changes the pin generator, `tools/hwcaps/model.py`, and the rule frees no Python file), 329 (it also made a library public in a component's build file), 380 (the pin tables, D-101) and 390 (D-43).
335 and 527 are free beyond scenarios B and A.

## 15. Risks and migration

| Risk | Answer |
|---|---|
| The new link in vdev breaks many host, GUI, agent and ROS tests at once | SIM4a keeps every option and scenario name. It moves one message family at a time on its branch, and merges only with all of them moved |
| The clock hides a real overrun of the core | Injected stalls stay outside the rule; the native tests step exact times; loops on the boards stay Keep cases |
| A model agrees with our mistake | Each rule names its source; pins and waveforms stay on the bench |
| A proof fits the test, not the fault | The review checks each fault; entries take past defects first |
| CI gets slower | Limits of §13. The fault and QEMU jobs run beside the others; the stall sweep gets faster first (SIM3) |
| A freed area hides a defect | Full bench run, D-41 |
| A PR calls something portable that isn't | The path decides, not the author; only D-24 and D-38 leave a judgment, which the review checks; a path that the table doesn't know keeps the run |
| hw_tests T10a comes late | SIM3 to SIM9 don't need it. SIM10 waits |
| The user has no time for full bench runs | Overdue shows in the issue. While a run is overdue, no further area gets free |

**Migration.**

- vdev's command line, scenario files and state folder keep their meaning. A scenario that a typo makes invalid is refused from
  SIM3 on, so scripts with such a typo start to fail.
- HIL cases on vdev keep their names. `EXPECTED_UNREGISTERED` in `host/test/hil/_conformance.py` empties for vdev with SIM7.
- The present bench rule holds until SIM10 merges. Going back is one field in the area table.
- `static_analysis` Q8 and `hw_tests` touch some of the same files; the phases take `main` in before they finish.

## 16. What stays on hardware

- **By its nature:** the reasons and cases of [audit §6](audit.md#6-what-stays-on-hardware): 46 of 98 cases and 34 of 51 open checks.
- **By the rule:** PRs with changed machine code in boot, update and safety code, and in platform drivers and targets
  (D-15, D-26), whatever their software tests show.
- **Unexplained:** HD-10, HD-12, HD-19 and HD-26. HD-27 has its cause (D-100).
- **Aux timing:** transfers on real wires, held lines and the cutoff at the pins (hw_tests T11, T15, T17).
