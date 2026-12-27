# Findings

The significant findings, each complete enough to plan from. Tables and numbers
stay in the area documents and are linked.

- **Priority** is impact on the goals of the request: A high, B medium, C low. It is
  an audit rating, not a work order.
- **Confidence** labels are explained in the [README](README.md#evidence-labels).
- **Directions** are options. None is selected.
- **User answers** of 2026-12-27 are worked in; the full text is in
  [open questions](open-questions.md#answered-by-the-user-2026-12-27).

| ID | Finding | Priority |
|---|---|---|
| [HWT-01](#hwt-01) | Shared behavior is hardware-tested almost only on the S3 | A |
| [HWT-02](#hwt-02) | Cases and tools bind to a board in many places | A |
| [HWT-03](#hwt-03) | The fixture suites of the two mains are parallel copies | B |
| [HWT-04](#hwt-04) | H723 stall, crash and watchdog paths have no runner case | A |
| [HWT-05](#hwt-05) | Wired aux tests run outside the runner and need a person every time | A |
| [HWT-06](#hwt-06) | The aux harness is tied to one bench and to fixed board pairs | B |
| [HWT-07](#hwt-07) | `aux_hil_bench.py --main h723` takes the wrong board lock | A |
| [HWT-08](#hwt-08) | Changed-path selection is too broad, and sometimes picks the wrong board | B |
| [HWT-09](#hwt-09) | Fixed observation windows dominate run time | B |
| [HWT-10](#hwt-10) | Many short CLI processes and a double guard per case | C |
| [HWT-11](#hwt-11) | Every normal S3 case runs again on the generic image | B |
| [HWT-12](#hwt-12) | The UART HIL app costs an image for low yield | C |
| [HWT-13](#hwt-13) | Hardware tests have many entry points and report formats | A |
| [HWT-14](#hwt-14) | ST-Link is in use without a supported path | A |
| [HWT-15](#hwt-15) | Probe identity and reliability are not established | A |
| [HWT-16](#hwt-16) | F411 flashing and reset need hands | A |
| [HWT-17](#hwt-17) | Power loss, held lines and waveforms have no automated source | B |
| [HWT-18](#hwt-18) | The scheduled hardware run mostly fails for lack of a board | B |
| [HWT-19](#hwt-19) | Runs build before they check that the board is there | B |
| [HWT-20](#hwt-20) | The hardware release gate is unenforced and covers the S3 only |C |
| [HWT-21](#hwt-21) | VS Code can't start any HIL test | B |
| [HWT-22](#hwt-22) | Waiting for a person is the main hardware delay of a PR | A |
| [HWT-23](#hwt-23) | One fixture and one aux harness serialize the bench | C |
| [HWT-24](#hwt-24) | The S3's real OTA case never runs in a suite | B |
| [HWT-25](#hwt-25) | Raw evidence lives on one PC and in unlike formats | B |
| [HWT-26](#hwt-26) | Documents and decisions lag the bench | B |
| [HWT-27](#hwt-27) | GUI, agent and ROS hardware tests are outside every process | C |
| [HWT-28](#hwt-28) | Known unstable cases stay open | C |
| [HWT-29](#hwt-29) | Loop placement runs twice on the S3 | C |

## HWT-01

**Shared behavior is hardware-tested almost only on the S3**

- **Current:** one pytest case serves both mains. Core, safety, sources, capture,
  test generator, identity, absent IMU and bare aux bus cases run on the S3 only.
- **Evidence:** verified. [Matrix](main-controller-parity.md#coverage-matrix);
  `host/test/hil/test_conformance.py:17`.
- **Affected:** S3-01 to S3-09, 14, 15, 17, 23 to 26; H723.
- **Root cause:** the default marker is `boards=('esp32s3',)`
  (`conftest.py:286`); the raw smokes open a UART and assert an S3 identity.
- **Impact:** regressions in shared code that depend on the H723's scheduler,
  storage or drivers appear late or by hand.
- **History:** the suite predates the H723. Phases M7 to M10 added separate files.
- **Directions:** opt cases in one by one; a board adapter with capability
  markers; only the high-value gaps.
- **Benefits:** real parity; a third main gains the same cases.
- **Depends on:** HWT-02 for the larger options.
- **Risks:** longer H723 runs; new failures from criteria tuned to the S3.
- **Confidence:** high. **Unknown:** which S3 cases pass on the H723 unchanged.
- **User input:** which shared behaviors must be equal on both.

## HWT-02

**Cases and tools bind to a board in many places**

- **Current:** `conftest.py` has 12 lines that test the board kind, 12 case files
  build their own endpoint, and `inventory.py`, `hil.py` and `bench_fw.py` branch
  throughout.
- **Evidence:** verified. [Causes](main-controller-parity.md#why-the-split-exists),
  [third controller](main-controller-parity.md#adding-a-third-main-controller).
- **Affected:** all runner tests, any future main.
- **Root cause:** no interface between the behavior under test and the board
  (endpoint, reboot, pins by role, fault images, flash, recovery).
- **Impact:** each new board repeats cases; coverage gaps stay invisible because
  a case that isn't opted in is not reported as missing.
- **History:** multi_controller chose separate locks and files so S3 work wasn't
  blocked (multi_controller/D-53).
- **Directions:** board adapters; capability-based markers; a generated coverage
  table from markers.
- **Benefits:** scalability, which the request makes a central requirement.
- **Depends on:** the offline harness tests, which can hold behavior fixed.
- **Risks:** changing the code that guards the bench.
- **Confidence:** high on the facts, medium on the size of the work.
- **Unknown:** which third MCU, if any, and its link and update path.
- **User input:** answered: other mains or auxes may come. Open: which.

## HWT-03

**The fixture suites of the two mains are parallel copies**

- **Current:** `test_fixture.py` (743 lines) and `test_h723_fixture.py` (936).
  Four helpers are identical; most cases are 0.6 to 0.8 similar.
- **Evidence:** verified, [R-03](redundancy-audit.md#r-03-two-fixture-modules).
- **Affected:** S3-F1 to F8, H7-F1 to F9.
- **Root cause:** M10b kept the qualified S3 suite untouched.
- **Impact:** fixes and tolerances drift. Example: the H723 clock case sleeps a
  fixed 60.5 s, while the S3 case counts time already elapsed.
- **History:** multi_controller/D-160 added separate H723 channels.
- **Directions:** move helpers only; one body with a channel map and limits;
  leave as is and fix drift by hand.
- **Benefits:** one place for a measured rule; less work for new boards.
- **Depends on:** both harnesses wired for re-qualification.
- **Risks:** loss of qualified evidence until rerun.
- **Confidence:** high. **Unknown:** reasons for each differing tolerance.
- **User input:** no.

## HWT-04

**H723 stall, crash and watchdog paths have no runner case**

- **Current:** `crash`, `starve`, `late-start`, `tim5-stall` and `selftest` images
  are flashed by hand and read from LED blinks. The runner covers only the loader
  hold after `fault` and `hang`.
- **Evidence:** verified. [bench.md](../../docs/bench.md#startup-test-images); open
  checks `h723-loop-starvation`, `h723-loader-hardware`.
- **Affected:** BX-09; the H723's safety behavior.
- **Root cause:** the runner allows only `normal` for H723 cases
  (`conftest.py:292`); results were designed for a bench without a probe or
  console (multi_controller/D-38, D-39).
- **Impact:** the platform half of loop-stall and watchdog safety is not
  regression-tested. This is the most important coverage gap.
- **History:** passed by hand in phases M7 and M9.
- **Directions:** runner images with cases that read the crash record; the
  fixture reads the LED (as in the recovery suite); ST-Link reads RAM.
- **Benefits:** safety coverage on both mains, closes open checks.
- **Depends on:** image builds (cheap); fixture binding or a probe for some.
- **Risks:** a stuck image needs the recovery path; that path is proven for
  `hang`.
- **Confidence:** high. **Unknown:** which images keep USB answering.
- **User input:** no, beyond bench approval.

## HWT-05

**Wired aux tests run outside the runner and need a person every time**

- **Current:** `aux_hil_bench.py` holds all wired cases. It refuses to run
  without a terminal and confirms the wiring at each case. The `aux-pair` suite is
  empty.
- **Evidence:** verified. `aux_hil_bench.py:233`, `1441`; `tools/hil.py:54`; 7
  retained runs stopped at the wiring prompt; one-off wrappers in the retained
  folders replace the prompts.
- **Affected:** AX-01 to AX-20, BX-03, BX-04.
- **Root cause:** the script predates the runner, and prompts stand in for
  equipment: resets, line faults, flashing, meters.
- **Impact:** the tests with the best defect yield run least, only with an
  operator, with no rerun, recovery command or log entry.
- **History:** `hil_automation` phase E plans to turn checkpoints into fixture
  actions; not started.
- **Directions:** [five in the aux document](aux-controller-parity.md#solution-directions-none-selected).
- **Benefits:** hands-free after the start: `steady`, `hold`, `update`, disarmed `closed-loop`.
- **Depends on:** HWT-14, 16 for F411 cases; the user's rule that a
  wired run asks first.
- **Risks:** driving a miswired bus without a check. An electrical check would
  have to replace the question.
- **Confidence:** high. **Unknown:** real run times (HWT-25).
- **User input:** answered: flashing needs no question, a wired run does, since only
  the user can confirm the wiring. So `aux-pair` can be automated after one
  confirmation, not fully unattended. Open: whether one confirmation covers a
  session.

## HWT-06

**The aux harness is tied to one bench and to fixed board pairs**

- **Current:** the S3 main path uses constant port names and a constant device ID;
  S3 main × F411 is not supported; wiring tables and case sets are constants.
- **Evidence:** verified. `aux_hil_bench.py:37`, `44–66`, `1652–1655`.
- **Affected:** AX cases with an S3 main; any new main or aux.
- **Root cause:** written for the first two-devkit bench; the H723 path came
  later and does use the inventory.
- **Impact:** S3 main × aux hasn't been run since 2026-12-07; new boards need code.
- **History:** aux_controller/D-1, D-12; multi_controller/D-166.
- **Directions:** inventory for every path; wiring in the inventory; cases with
  declared requirements; pairwise selection rules.
- **Benefits:** new aux MCUs, controlled matrix growth.
- **Depends on:** HWT-05 decides where the code lives.
- **Risks:** more validation in the inventory loader.
- **Confidence:** high. **Unknown:** whether S3 × F411 is a supported product
  pair.
- **User input:** answered: more aux controllers may come. Open: S3 × F411.

## HWT-07

**`aux_hil_bench.py --main h723` takes the wrong board lock**

- **Current:** every run and `--restore` acquire `BenchLock()`, the S3's lock, and
  check the S3's recovery record. The H723's lock is not held.
- **Evidence:** verified in code, `aux_hil_bench.py:1728` and `1756`. Compare
  `h723_uart_bench.py:391`, which takes the right one. Not reproduced on hardware.
- **Affected:** all AX cases with the H723; parallel H723 runs and flashes.
- **Root cause:** the lock call was not changed when the H723 main was added.
- **Impact:** an H723 HIL run or flash could start in the middle of a wired aux
  run. An S3 run is blocked for no reason. A pending H723 recovery record isn't
  seen.
- **History:** multi_controller/D-53 defines one lock per board.
- **Directions:** take the lock of the selected main; take both.
- **Benefits:** safety. **Depends on:** nothing. **Risks:** very low.
- **Confidence:** high. **Unknown:** none.
- **User input:** no. Filed as
  [#511](https://github.com/drivelinkorg/drivelink_v2/issues/511).

## HWT-08

**Changed-path selection is too broad, and sometimes picks the wrong board**

- **Current:** H723-only firmware and scripts select the S3's full `bare` or even
  `nightly`; aux firmware selects S3 cases that can't run it; the H723 has no case
  filter; one changed case file selects the whole suite.
- **Evidence:** verified by running the rules offline.
  [Table](performance-audit.md#selection); `tools/hil.py:73–166`.
- **Affected:** every PR that uses `--affected`.
- **Root cause:** first-match rules with catch-alls (`firmware/`,
  `host/test/*.py`) written when the S3 was the only board.
- **Impact:** 13 to 27 min of needless S3 time, and false confidence for aux and
  bench-script changes.
- **History:** B1 and later phases extended the lists by hand.
- **Directions:** per-board path sets; derive from the build graph as CI does;
  derive from case imports; report "nothing tests this" as a result.
- **Benefits:** shorter runs, honest gaps.
- **Depends on:** HWT-05 for aux suites.
- **Risks:** a rule that skips needed coverage. Existing offline tests help.
- **Confidence:** high. **Unknown:** how often `--affected` would be used if it
  were precise (11 of 149 runs).
- **User input:** no. Filed as
  [#512](https://github.com/drivelinkorg/drivelink_v2/issues/512).

## HWT-09

**Fixed observation windows dominate run time**

- **Current:** clock runs of 180 s, source timing of 2 × 35 s, stack windows of
  35 s. They are 40 % of S3 `bare-bench` and 81 % of H723 `bare` test time.
- **Evidence:** verified, [fixed waits](performance-audit.md#fixed-waits);
  `time_smoke.py:14`, `test_loop_affinity.py:23`,
  `smoke_sources_firmware.py`.
- **Affected:** S3-05, 19, 21, 27; H7-02; H7-F9.
- **Root cause:** durations carry a wide margin over the contract (30 s of ping
  span) after a 22 s run failed twice.
- **Impact:** about 5 to 6 min in each run.
- **History:** raised to 180 s on 2026-12 evidence.
- **Directions:** long windows only before a release; merge idle and traffic;
  observe stacks during other cases; end on enough evidence, not on time.
- **Benefits:** H723 `bare` could be 3 to 6 min shorter (estimate).
- **Depends on:** an offline replay of recorded samples.
- **Risks:** missed slow drift or rare stack peaks.
- **Confidence:** high on cost. **Unknown:** the shortest window that keeps the
  same detection.
- **User input:** no.

## HWT-10

**Many short CLI processes and a double guard per case**

- **Current:** each command is a new CLI process, about 2,640 in a `bare-bench`.
  The guard runs before and after each case (2.4 s S3, 4.7 s H723).
- **Evidence:** verified from transcripts, [overhead](performance-audit.md#recurring-overhead).
- **Affected:** all runner cases.
- **Root cause:** cases exercise the CLI as a user would; the guard was built to
  find which case left the board dirty.
- **Impact:** 6 % for the guard; the process share is not measured.
- **History:** design choice of `hil_automation` phase A.
- **Directions:** one guard between cases; a persistent client for setup steps;
  the CLI only where it is under test.
- **Benefits:** maybe minutes per run. **Depends on:** measurement first.
- **Risks:** hides reconnect faults; blurs blame.
- **Confidence:** high on counts, low on savings. **Unknown:** the cost of a process
  start against its command.
- **User input:** no.

## HWT-11

**Every normal S3 case runs again on the generic image**

- **Current:** `nightly` and `--generic` repeat 22 cases.
- **Evidence:** verified, [R-04](redundancy-audit.md#r-04-everything-again-on-the-generic-image).
- **Affected:** S3-01 to S3-21; release evidence.
- **Root cause:** `release-check` requires each normal case on both images.
- **Impact:** 9 to 14 min per full run. No generic-only failure in the retained
  runs.
- **History:** added with the image split so that a release covers both.
- **Directions:** a chosen subset; full repeat only for a release; alternate
  images between runs.
- **Benefits:** shorter full runs. **Depends on:** HWT-20.
- **Risks:** an image-specific fault in an omitted case.
- **Confidence:** high. **Unknown:** which cases can depend on the image.
- **User input:** answered: a release needs no hardware evidence for now, so the
  release check no longer forces the full repeat.

## HWT-12

**The UART HIL app costs an image for low yield**

- **Current:** 22 transport cases on a separate app, `nightly` only.
- **Evidence:** verified: 352 passes, 0 failures. Overlap with native framing
  tests is inferred from their subjects.
- **Affected:** S3-28.
- **Root cause:** it predates the native link tests and the main firmware's smokes.
- **Impact:** about 1.5 min, a third image, special cases in the harness
  (`conftest.py:524`).
- **History:** `hil_automation` phase A2 took the existing suite in as the `hil-app` image.
- **Directions:** keep for transport changes only; move the unique cases to the
  main firmware; keep as is.
- **Benefits:** simpler runner. **Depends on:** a case-by-case comparison.
- **Risks:** loses the only test of the driver under maximum bursts.
- **Confidence:** medium. **Unknown:** unique coverage per case.
- **User input:** no.

## HWT-13

**Hardware tests have many entry points and report formats**

- **Current:** `hil.py`, direct pytest, six bench programs, five raw smokes,
  module smokes, GUI variables, ROS and package checks, and 51 procedures. Four
  report formats.
- **Evidence:** verified, [inventory](test-inventory.md) groups A to G.
- **Affected:** developers and agents.
- **Root cause:** each phase built the tool that its hardware needed.
- **Impact:** hard to find what exists; safety, lock and recovery rules are
  repeated and drift (HWT-07); an agent reads long docs before each session.
- **History:** `hil_automation` phase A unified the bare S3 smokes only.
- **Directions:** one front end that lists and starts everything; shared session
  code (lock, snapshot, report) under separate programs; docs index only.
- **Benefits:** discoverability, one place for safety rules.
- **Depends on:** HWT-02, HWT-05.
- **Risks:** a large runner that is hard to change.
- **Confidence:** high. **Unknown:** none.
- **User input:** preference on one tool or several.

## HWT-14

**ST-Link is in use without a supported path**

- **Current:** used in at least seven logged bench steps since 2026-12-25. Only
  register reads are committed. Flash and reset went through scripts that are not
  in the repository.
- **Evidence:** verified, [state today](stlink-assessment.md#state-today).
- **Affected:** BX-02 to 05, F411 flash and reset, H723 rescue and diagnosis.
- **Root cause:** decisions still say that there is no probe.
- **Impact:** results that others can't reproduce; no approval rule for a tool
  that can write everything; gains not available to normal runs.
- **History:** multi_controller/D-30, D-37, D-39; aux_controller/D-1.
- **Directions:** a probe entry in the inventory with one shared SWD module; flash
  route in `bench_fw.py`; diagnostics only; debug configurations.
- **Benefits:** [where it helps](stlink-assessment.md#where-it-would-help).
- **Depends on:** HWT-15.
- **Risks:** wrong-board writes, option bytes, altered watchdog behavior,
  replacing tests that must use the real path.
- **Confidence:** high. **Unknown:** see HWT-15.
- **User input:** answered: any use, no approval, while no motor is connected. Open:
  whether that includes option bytes.

## HWT-15

**Probe identity and reliability are not established**

- **Current:** the only probe seen on this PC is a clone with the serial
  `000000000001`. Reads were trusted only at 25 kHz and when two agreed; writes
  worked at full speed.
- **Evidence:** verified, [reliability](stlink-assessment.md#reliability-seen-so-far).
  That the second probe has the same serial is a **hypothesis**.
- **Affected:** everything that would use two probes at once.
- **Root cause:** clone hardware; wiring not characterized.
- **Impact:** selection by serial may pick the wrong MCU. The chip ID check
  (0x483, 0x431) is a safety net.
- **History:** first used for pin drive phase P5, whose reader added the double read.
- **Directions:** measure; select by USB location; replace a probe; chip-ID check
  before any write.
- **Benefits:** a basis for HWT-14. **Depends on:** both probes
  connected; no approval needed.
- **Risks:** unattended writes to the wrong board.
- **Confidence:** high on the first probe. **Unknown:** the second probe, NRST
  wiring, speed limits.
- **User input:** **yes**, probe models and wiring.

## HWT-16

**F411 flashing and reset need hands**

- **Current:** ROM DFU with BOOT0 and NRST for every F411 flash; prompts for NRST.
- **Evidence:** verified. `bench_fw.py:1171–1300`; prompts at
  `aux_hil_bench.py:751, 773, 790, 844, 1490, 1495`.
- **Affected:** AX-04, 15 to 19, BX-04, BX-10.
- **Root cause:** aux_controller/D-1; the aux has no software DFU request.
- **Impact:** one to four manual steps per aux session; blocks unattended F411
  tests.
- **History:** the update path through the main came later (phase 10b) and works
  only with a healthy bootloader.
- **Directions:** ST-Link; update through the main for the app; wired BOOT0; a
  software DFU request in the aux firmware.
- **Benefits:** the largest single step to unattended aux tests.
- **Depends on:** HWT-14, 15.
- **Risks:** ROM DFU still needs its own test.
- **Confidence:** high; the replacement was shown in retained sessions.
- **Unknown:** reset lines shared by probe and main.
- **User input:** wiring.

## HWT-17

**Power loss, held lines and waveforms have no automated source**

- **Current:** pulled USB plugs, a finger on SDA, a scope that is not there. 19
  aux runs wait for a trace.
- **Evidence:** verified, [by intervention](automation-audit.md#by-intervention).
- **Affected:** AX-03, 05, 09 to 16, 19; `h723-install-power-cut`;
  `aux-scope-waveforms`.
- **Root cause:** equipment. The fixture doesn't tap the aux bus yet.
- **Impact:** electrical and power-fail behavior is checked rarely; `pending`
  hides that the device-side checks passed.
- **History:** `hil_automation` phase E; aux_controller phase 12.
- **Directions:** fixture bus tap; open-drain fixture lines; switched USB or load
  switch; logic analyzer; split verdicts.
- **Benefits:** closes several open checks. **Depends on:** free fixture pins.
- **Risks:** a tap can disturb 10 MHz SPI.
- **Confidence:** high. **Unknown:** pin and bandwidth budget of the fixture.
- **User input:** **yes**, equipment to buy or not.

## HWT-18

**The scheduled hardware run mostly fails for lack of a board**

- **Current:** 19 nights, 3 passes. 7 failures had no board connected.
- **Evidence:** verified, [scheduled runs](execution-workflow-audit.md#scheduled-runs-2026-12-09-to-2026-12-27).
  Two
  logs give no cause.
- **Affected:** the private workflow; S3.
- **Root cause:** the bench was never properly set up for the nightly (user,
  2026-12-27).
- **Impact:** noise, about 1.5 h of PC time, no defect found, a gate never met.
- **History:** phase B1; the variable was turned on although the docs say to wait.
- **Directions:** retire the schedule; keep dispatch only; retire the private
  repository; a reminder of the last full run.
- **Benefits:** less to maintain. **Depends on:** HWT-20.
- **Risks:** nobody notices that `main` hasn't been tested for weeks.
- **Confidence:** high.
- **Unknown:** other uses of the private repository.
- **User input:** the schedule ends by the user's direction. Open: dispatch and
  repository.

## HWT-19

**Runs build before they check that the board is there**

- **Current:** the runner takes the lock, then with `--build-host` runs the whole
  `host-win` check (`tools/hil.py:600`), and only then looks for the board. The
  bench stays locked meanwhile.
- **Evidence:** verified; median 11 min in the retained runs, 4.1 h in total.
- **Affected:** scheduled runs mainly.
- **Root cause:** the order protects the board from an unbuildable host (inferred).
- **Impact:** 6 to 17 min lost per failed night.
- **History:** added with the private workflow in `hil_automation` phase B1.
- **Directions:** cheap port check first; use a CI-built CLI of the same commit;
  build only the CLI.
- **Benefits:** fast failure. **Depends on:** whether HWT-18 removes the case.
- **Risks:** none found for the port check.
- **Confidence:** high. **Unknown:** none. **User input:** no.

## HWT-20

**The hardware release gate is unenforced and covers the S3 only**

- **Current:** `hil.py release-check` is a manual step. `release.py` commits and
  tags without it, CI doesn't know it, and the H723 has no gate.
- **Evidence:** verified. `docs/development.md:1383`, `tools/hil.py:1352`.
- **Affected:** releases; H723 firmware.
- **Root cause:** evidence is local, CI is remote; the check was written before
  the H723 shipped.
- **Impact:** a release can go out with no hardware run at all.
- **History:** user priority: no release before multi-controller is done, so no
  harm yet.
- **Directions:** `release.py` calls the check and refuses; a signed or committed
  result file; H723 and aux suites in the rule; a suite named for its purpose.
- **Benefits:** a gate that survives the end of nightlies.
- **Depends on:** HWT-11, HWT-18.
- **Risks:** a missing board blocks a release; an override is needed.
- **Confidence:** high.
- **Unknown:** required set per release.
- **User input:** answered: no hardware evidence is required for now, and
  `release.py` need not refuse. This is an accepted state, not a gap to close now;
  the priority falls to C.

## HWT-21

**VS Code can't start any HIL test**

- **Current:** 40 tasks, none for HIL, H723, F411, fixture or aux.
- **Evidence:** verified, [workflow audit](execution-workflow-audit.md#starting-tests-by-hand-today).
- **Affected:** all manual runs.
- **Root cause:** tasks were written for the S3 firmware and host work.
- **Impact:** long commands with many flags; the intended way of working doesn't
  exist yet.
- **History:** no decision found; the tasks were not extended when the runner came.
- **Directions:** [task sets](execution-workflow-audit.md#possible-task-sets-not-a-selection).
- **Benefits:** direct answer to the intended future.
- **Depends on:** HWT-13, HWT-05.
- **Risks:** many tasks to maintain; a killed terminal leaves a recovery record.
- **Confidence:** high. **Unknown:** which groups the user wants at hand.
- **User input:** **yes**.

## HWT-22

**Waiting for a person is the main hardware delay of a PR**

- **Current:** 2 to 40 h from "software done" to "bench recorded" in ten sampled
  PRs, for runs of 10 to 60 min.
- **Evidence:** verified commit times; run share is an estimate.
  [Table](performance-audit.md#waiting-for-people).
- **Affected:** all PRs with a bench part.
- **Root cause:** approval per step, manual wiring, flash and buttons, one
  operator. Nights are included.
- **Impact:** larger than any run-time saving.
- **History:** the approval rules date from a bench with unknown wiring.
- **Directions:** flash and ST-Link steps without questions; one wiring
  confirmation for a session; batch approval for a whole plan; fewer manual steps (HWT-05, 16).
- **Benefits:** bench parts in the same session as the code.
- **Depends on:** user policy.
- **Risks:** driving pins on a changed bench. Powered tests must stay attended.
- **Confidence:** medium: causes can't be separated.
- **Unknown:** split between approval, wiring and absence.
- **User input:** answered for flashing, ST-Link and wired runs. Open: the scope of
  one wiring confirmation.

## HWT-23

**One fixture and one aux harness serialize the bench**

- **Current:** both mains share one Pico and one `fixture.lock`; the UART bench
  takes three locks; one aux harness at a time.
- **Evidence:** verified. **Affected:** groups B, C, D, BX-06.
- **Root cause:** equipment.
- **Impact:** S3 and H723 fixture runs can't overlap; small today with one
  operator.
- **History:** decided 2026-12-10 that the RP2350 is the only fixture; multi_controller/D-53
  gives shared equipment its own lock.
- **Directions:** a second fixture; scheduling in one command; nothing.
- **Benefits:** parallel boards. **Depends on:** real demand.
- **Risks:** more hardware to maintain.
- **Confidence:** high. **Unknown:** whether parallel runs disturb timing cases.
- **User input:** equipment.

## HWT-24

**The S3's real OTA case never runs in a suite**

- **Current:** `test_ota_bench` is deferred unless two images are given by hand.
- **Evidence:** verified. `case_deferrals`, `tools/hil.py:365`; 4 retained passes,
  about 63 s.
- **Affected:** S3-22; the S3 update path. A change to `ota_smoke.py` selects this
  case and then defers it.
- **Root cause:** the runner doesn't build an OTA pair for the S3, and flashes by
  slot write instead of OTA.
- **Impact:** the update path of the S3 is regression-tested on vdev only.
- **History:** the H723 runner uses OTA for each flash (multi_controller/D-146).
- **Directions:** build the pair as for the H723; flash the S3 by OTA; keep
  manual.
- **Benefits:** parity for about 1 to 2 min.
- **Risks:** more flash wear; a failed update needs the slot recovery.
- **Depends on:** nothing. **Confidence:** high. **Unknown:** none.
- **User input:** no.

## HWT-25

**Raw evidence lives on one PC and in unlike formats**

- **Current:** `C:/hil/state` without backup; private artifacts expire after 30
  days; aux, pin-drive and UART reports lack times and aren't read by
  `hil.py review` or `log`.
- **Evidence:** verified, [retention](execution-workflow-audit.md#evidence-retention).
- **Affected:** all evidence cited in the hardware log.
- **Root cause:** each program defines its report; the log stores paths.
- **Impact:** evidence can be lost; this audit could not time aux runs.
- **History:** `hil_automation` phase A3 defined the runner's report; the bench scripts kept
  theirs.
- **Directions:** one report schema; a compact committed summary; an archive.
- **Benefits:** measurement, review, traceability. **Depends on:** HWT-13.
- **Risks:** repository size; private data in evidence (device IDs, paths).
- **Confidence:** high. **Unknown:** required retention.
- **User input:** retention.

## HWT-26

**Documents and decisions lag the bench**

- **Current:** probe decisions are outdated; `docs/bench.md` says to keep the
  nightly off, but it is on; `docs/development.md:924` describes two boards, the
  workflow runs one; the S3 fixture approval is ambiguous
  ([#433](https://github.com/drivelinkorg/drivelink_v2/issues/433)); fixture and
  suite names come from phases.
- **Evidence:** verified. **Affected:** agents, who follow these texts literally.
- **Root cause:** the private repository and the bench change outside the PRs that
  update the docs.
- **Impact:** wrong or needless steps.
- **History:** phase B1 set the rule for the nightly variable; its last box is unticked.
- **Directions:** revise with the initiative; less state in prose, more in tools.
- **Benefits:** shorter, correct instructions. **Depends on:** the decisions above.
- **Risks:** low. **Confidence:** high. **Unknown:** none.
- **User input:** the decisions themselves.

## HWT-27

**GUI, agent and ROS hardware tests are outside every process**

- **Current:** twelve GUI bench functions started by environment variables,
  package and ROS checks by hand. No selection, inventory or shared log format.
- **Evidence:** verified, [group F](test-inventory.md#f-gui-agent-and-ros-tests-that-need-a-device).
- **Affected:** GU, AG and RO rows; aux `agent` and `ros` cases.
- **Root cause:** they need other hosts (WSL, Pi) or a person watching.
- **Impact:** small: most logic is tested in the library and on vdev.
- **History:** no decision found to leave them out or bring them in.
- **Directions:** run the bare-board GUI functions from the runner; leave the rest
  documented.
- **Benefits:** the GUI's OTA and link trial on real links.
- **Depends on:** a GUI build on the bench PC.
- **Risks:** GUI timing failures blamed on the board.
- **Confidence:** medium. **Unknown:** defects they found.
- **User input:** scope.

## HWT-28

**Known unstable cases stay open**

- **Current:** `test_h723_stack` after an OTA boot
  ([#419](https://github.com/drivelinkorg/drivelink_v2/issues/419)), `test_motor_mock`
  setup ([#420](https://github.com/drivelinkorg/drivelink_v2/issues/420)), servo
  park loop ([#493](https://github.com/drivelinkorg/drivelink_v2/issues/493)),
  recovery hint crash
  ([#437](https://github.com/drivelinkorg/drivelink_v2/issues/437)).
- **Evidence:** issues and retained reports; causes partly unproven.
- **Affected:** H7-03, S3-09, S3-12, H723 recovery.
- **Root cause:** each its own; one shared theme is commands kept alive by a
  Python loop over many CLI processes.
- **Impact:** 8 passes after rerun in 149 runs; reruns can hide a real fault.
- **History:** the stall case of the same family was fixed in
  [396](https://github.com/drivelinkorg/drivelink_v2/pull/396).
- **Directions:** fix one by one; record rerun rates per case.
- **Benefits:** trust in a red result. **Depends on:** nothing.
- **Risks:** loosening limits instead of finding causes.
- **Confidence:** medium. **Unknown:** the cause of #420.
- **User input:** no.

## HWT-29

**Loop placement runs twice on the S3**

- **Current:** `test_loop_affinity_link` contains all of `test_loop_affinity` on
  the bench.
- **Evidence:** verified, [R-01](redundancy-audit.md#r-01-loop-placement-runs-twice-on-the-s3).
- **Affected:** S3-18, S3-19. **Root cause:** the stack case was added beside the
  vdev-capable one.
- **Impact:** 17 to 34 s per run.
- **Directions:** first case on vdev only; one case with two checklist IDs.
- **Benefits:** small and safe. **Depends on:** nothing. **Risks:** checklist
  mapping. **History:** none found.
- **Confidence:** high. **Unknown:** none. **User input:** no.
