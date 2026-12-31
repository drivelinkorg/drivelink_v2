# Simulation — Roadmap

[Design](design.md) · [Decisions](decisions.md) · [Status](status.md) ·
[Workflow](workflow.md).

The audit ([report](audit.md)) and the plan are finished; SIM3 to SIM15 build it. One PR for each phase. Each phase
stays under about 4000 changed lines (*estimate*); its own planning sizes it again. Only SIM10 uses the bench.

## Order

| Wave | Phases |
|---|---|
| 1 | SIM1a, SIM1b, SIM1c, at the same time if wanted |
| 2 | SIM1d |
| 3 | SIM2 |
| 4 | SIM3, SIM6, SIM8 |
| 5 | SIM4a, SIM7, SIM12a |
| 6 | SIM4b, SIM5 |
| 7 | SIM9 |
| 8 | SIM10, once hw_tests T10a has merged |
| 9 | SIM11, SIM13 |
| 10 | SIM12b, once hw_tests T10b has merged; SIM14 |
| Last | SIM15, 30 firmware PRs after SIM11 |

- At most three sessions at once, those of `hw_tests` included. If places are short, the way to SIM10 goes first:
  SIM3, SIM4a, SIM4b, SIM5, SIM6, SIM9.
- SIM12a has a date from outside: hw_tests T12 waits for it with the end of the old aux script.
- **Conflicts:** SIM4a and SIM7 both edit `host/vdev/src/main.cpp` and `CMakeLists.txt`. The one that merges second
  takes `main` in. SIM4b and SIM5 both touch the native `rtos_util`.

The user's request calls SIM0 Phase 1, SIM1a to SIM1d Phase 2 and SIM2 Phase 3.

## SIM1 — Audit

### SIM1a — Hardware tests, history and baselines

- **Scope:**
  - Bring the `hw_tests` inventory up to date with `main`, T1 to T6 as far as merged, by listing
    the differences only.
  - Give every hardware case and every open check a class, a confidence and a reason
    ([design §6](design.md#6-audit-method)). Start with the bare-board suites of both mains and
    the wired aux pairs (D-11).
  - An area table: the paths of each area, the cases that a change there selects today
    (`tools/hil.py`, hw_tests/D-35) and their classes. It shows which cases keep an area on the bench.
  - Defects that hardware found: from the hardware log, PR descriptions, issues and fixes. For
    each, whether software could have caught it, and with what.
  - The reverse: bench runs for PRs that found nothing, by changed area.
  - The baseline of every measure in [design §4](design.md#4-measures), with its counting rule.
  - The list of paths and cases that count as boot, update and safety.
- **Depends on:** SIM0.
- **Gate:**
  - No case or open check without a class, and no Keep without a listed reason and its evidence.
  - Every firmware path that selects a hardware case belongs to an area.
  - Every measure has a baseline that can be counted again from its rule, or the reason why it can't
    be measured.
  - The defect history names its sources and window, and says for each defect whether software could
    have caught it.
  - The list of boot, update and safety paths and cases is complete enough for the user to confirm.
- **Plan:** [phase-sim1a.md](phase-sim1a.md)

### SIM1b — Simulation architecture and parity

- **Scope:**
  - A map of vdev, the native backends, `i2c_sim`, `mod_mock`, the simulated aux and its plant, the
    native fakes, and the tests that use each.
  - Parity: for each core service, module type, bus, aux function and platform backend, whether
    the simulation runs production code, a model, a fake or nothing, and what that hides.
  - Fidelity and reproducibility: clocks and scheduling, seeds, tests that depend on PC load (issue
    #439, the 10 Hz test rates).
  - Quality: redundancy between fakes, models and backends; seams; what a new main, aux and module
    costs, walked through on paper for one part of each family of D-12.
  - Use by agents and on the PC: starting, scenarios, state and results, debugging, VS Code.
  - Test time on Linux and Windows, by group, against the CI budget (D-10).
  - Technical debt and gaps, each with its effect on the bench.
- **Depends on:** SIM0.
- **Gate:** a parity row for every module type in the [platform reference](../../docs/platforms.md),
  every core service and bus, every component directory below `firmware/platforms/esp_idf/` and
  `firmware/platforms/stm32/`, every aux function, and `aux_controller/runtime/`. Each finding points at
  code or a measurement.
- **Notes:** measurements use vdev and the native tests on the PC or CI results, never a board.
- **Plan:** [phase-sim1b.md](phase-sim1b.md)

### SIM1c — External tools and trials

- **Scope:**
  - Candidates by purpose: MCU and board emulators, SDK host builds, peripheral and bus models,
    plant and sensor models, deterministic scheduling and fault injection. QEMU, Espressif's QEMU
    and Renode are assessed in any case. The search is open to others.
  - For each: licence, activity, supported parts and peripherals for the S3, H723 and F411 and for the
    families of D-12, use in CI, speed, effort to add a missing peripheral.
  - Trials (D-7, D-8) for the candidates that could change a decision, with real DriveLink images.
  - How comparable firmware projects reduce hardware testing, where a primary source describes it.
- **Depends on:** SIM0.
- **Gate:** each candidate, with QEMU, Espressif's QEMU and Renode among them, has a verdict (adopt,
  consider, reject) with its reason, and a rating for each family of D-12. Each trial has its
  question, commands and outcome. Nothing breaks D-9.
- **Notes:** if the trials don't fit in one session, the documents merge first and the trials
  become a phase of their own, on which SIM1d then depends too.
- **Plan:** [phase-sim1c.md](phase-sim1c.md)

### SIM1d — Audit report

- **Scope:**
  - `audit.md` joins the three parts: verified findings, assumptions, limits and opportunities.
  - Options with benefit for the main measure, effort, complexity, upkeep and risk. A ranking,
    without a detailed plan.
  - The share of firmware PRs that could go without a bench run, as a range with its assumptions.
  - A proposal for each planned phase of `hw_tests` and for `hil_automation` D: keep, shrink or drop
    (D-2). With the user's yes, their roadmaps and decision logs change in this PR.
  - The findings gone through with the user, and the answers as decisions.
- **Depends on:** SIM1a, SIM1b, SIM1c.
- **Gate:** every number in the report is traceable to an evidence document. Contradictions
  between the parts are resolved or named. The user has answered the questions that SIM2 needs.
- **Plan:** [phase-sim1d.md](phase-sim1d.md)
- **Notes from earlier phases:**
  - SIM1a: 33 of the 53 firmware PRs of its window touch the boot, update and safety list, so the list
    limits the main measure. [Section 3](audit-hardware-tests.md#3-boot-update-and-safety) asks the user to
    confirm it, and whether equal object code may stand for the bench run and whether `diag` belongs on it.
  - SIM1a: tests alone take no area off the bench, because a suite is selected whole. The selection
    by case (hw_tests T10a) has to come with them.
  - SIM1a: five classes and four past defects depend on whether SIM1c can run a real image.
  - SIM1c: it can, for the S3, the H723, the F411 and the wired pair. [Its table](audit-external-tools.md#what-this-means-for-sim1as-open-classes)
    goes through the classes and defects of SIM1a.
  - SIM1c: a pass in an emulator proves a driver only as far as the model checks it; five of eight planted
    faults went unnoticed. Renode's verdict hangs on who keeps the models.

## SIM2 — Implementation plan

- **Scope:**
  - Architecture and approach in `design.md`, with the alternatives and why they lost.
  - Implementation phases in `roadmap.md` and `status.md`, ordered by their effect on the main
    measure against effort and risk, each with acceptance criteria that software alone can check.
  - Expected effect on every measure, risks with their answers, migration, and how success is
    measured afterwards.
  - The areas whose bench rule should change, with the evidence each needs (D-3, D-5), and the full
    bench run on `main` ([design §8](design.md#8-left-open-for-sim2)).
  - What stays dependent on hardware, and why.
- **Depends on:** SIM1d.
- **Notes from earlier phases:**
  - SIM1d: portable code comes first (D-33). The ranked options are in [audit §5](audit.md#5-options), and what
    is left to settle in [design §8](design.md#8-left-open-for-sim2).
  - SIM1d: these came here from other initiatives and need a phase: malformed and cut replies in `bus.sim`
    (D-30), an aux layout in the agent and ROS tests (D-32), motor and sensor models (D-31). The aux layout has
    to come before the end of hw_tests T12, which removes the old script.
  - SIM1d: `host/test/hil/_conformance.py` names the dropped phase D2 as the reason why it skips the full IMU
    checks. The phase that brings the sensor models gives it a new one.
  - SIM1d: until the malformed replies run in the simulation, `aux-fixture-timing` and `f411-aux-timing` keep those
    parts open.
- **Gate:** the user has approved the plan. No implementation phase starts before that.
- **Plan:** [phase-sim2.md](phase-sim2.md)

## SIM3 — Dependable tests, easier use

- **Scope:**
  - The four native cases that fail on a busy PC retry a request that was withdrawn, as the
    [test rules](../../firmware/test/CLAUDE.md) allow (#439, #544).
  - The stall sweep of the MPU6050 gets much faster without losing a combination of rate and tick, or moves its bulk to a nightly run (#545).
  - vdev refuses an unknown scenario action or a bad argument with a line of its own, and the Python helper raises on it (#542).
  - `dev.py vdev` passes on board, state, scenario file and test options, and sends one scenario action to a running
    vdev. VS Code gets debug entries for vdev and for one native test (SF-13). Recording and replay is dropped (D-46).
- **Depends on:** SIM2.
- **Gate:** affected CI jobs. **Part 2** on the user's Windows PC, without a board (D-58).
- **Acceptance:** the four cases pass 200 times each under the load of the [audit](audit-simulation.md#this-pc), and
  still fail when the state they check is wrong. The native suite takes at most half of its time in CI
  before. Every combination that the sweep covered is named with where it runs now. Tests show a refused scenario.
- **Notes from earlier phases:** PR #548 did the first three points of the scope, before this phase: `retryWithdrawn()`, the
  sweep with all its combinations in the same case (the cost was in `counterTotal()`), and `REFUSED` with tests. Left from
  the acceptance: 200 runs of each case under load (it did at least 60 on Windows), the check that the cases still fail on a wrong
  state, and the suite's time in CI.
- **Plan:** [phase-sim3.md](phase-sim3.md)

## SIM4 — The device's link in vdev

[Design §9](design.md#the-devices-own-link-and-reporter), D-34.

### SIM4a

- **Scope:** `Link` and `CoreLink` in vdev over a transport for TCP and PTY; platform hooks, identity, reboot handler;
  the scenarios as faults on frames, and `slow` in the command task (#546). vdev's own command dispatch, status, events and
  time answers go. The native tests of `CoreLink` cover a full queue, retries, every status flag, events and a DISARM that overtakes an ARM.
- **Depends on:** SIM3.
- **Gate:** affected CI jobs.
- **Acceptance:** PR-4 and PR-5 of the [audit](audit-simulation.md#fault-probes), planted once more, each fail a native and a vdev test.
  Every option and scenario of the [vdev README](../../host/vdev/README.md) works as before or its change is named there. All host, GUI,
  agent, ROS and HIL tests pass with no weaker assertion. The tests that use `slow` are listed with what changed for them: status now waits with the commands, diagnostic queries no longer do. No firmware source changes. A search finds no second status or time encoder.
- **Notes:** the largest change of the plan. If its planning finds over 4000 lines, it splits by TCP and PTY.
  PR #548 fixed #546 in vdev's present dispatch, and #543 in its reporter (SIM4b). `check_scenarios` in `host/test/integration.py`
  and the GUI's `disarmRacesDelayedArm` test the overtaken ARM and have to keep passing here.
- **Plan:** [phase-sim4a.md](phase-sim4a.md)

### SIM4b

- **Scope:** `diag.cpp`, `diag_reporter.cpp` and the device's diagnostics sink in vdev and in native tests of their own, over a small
  FreeRTOS header with a queue that can be peeked and the notification of the running task (the native `StoppableTask` exists). vdev's reporter and its record queue go (#543).
- **Depends on:** SIM4a.
- **Gate:** affected CI jobs.
- **Acceptance:** native tests cover the Boot event, latched, record, cleared and counter messages, flags, a full queue, retries and
  every query. A fault planted in each of these fails a test. No firmware source changes.
- **Notes from earlier phases:** SIM4a: vdev's reporter is `host/vdev/src/reporter.*`. It runs on vdev's main thread, sends through the device's `Link`,
  and `Server::startLink()` registers its query handler. `slow` doesn't hold diagnostic queries.
- **Part 2** (the user's PC, `/bench-run`, no board): the native tests on Windows, the new program 100 times under load (D-77).
- **Plan:** [phase-sim4b.md](phase-sim4b.md)

## SIM5 — A clock that waits

- **Scope:** the rule of [design §9](design.md#a-clock-that-waits) (D-35) in the native backends, on in vdev and off for tests that step by
  hand; injected stalls outside the rule; the vdev and HIL tests go from 10 Hz to the rates of the boards where they stand for a bench case.
- **Depends on:** SIM4a, SIM7 (D-82).
- **Gate:** affected CI jobs.
- **Acceptance:** the six HIL parts on vdev and `host-integration` pass 10 times in a row under the load of the
  [audit](audit-simulation.md#this-pc), delays of the host aside (D-81). A test halts vdev's process for 300 ms while it is armed: it stays armed. An injected loop stall still disarms in
  the time that the core sets. The HIL suite on vdev takes no longer than before.
- **Notes from earlier phases:** SIM4a: the native `Queue::receive()` with a timeout of 0 sleeps for up to a timer tick on MinGW, so a pass of
  `core_cfg` there can take 15 ms when no command waits. `slow` in `host/vdev/src/config_task.cpp` measures real time, and `core_cfg` runs at normal priority on Windows.
  SIM4b: vdev runs the device's diagnostics reporter, which waits in `ulTaskNotifyTake()` for `diag.poll_ms`, and `diag::setDisarmHandler()` can wait in
  `vTaskDelay()`. Both are timed waits in `rtos_util/backend/native/freertos/`, over the native `rtos_util`, so the clock has to cover them. The reporter also compares
  `diag::platform::nowUs()`, vdev's boot clock, for its retry after 100 ms and the counter period.
  SIM7: these HIL cases that stand for a bench case run at `VDEV_LOOP_HZ` (10 Hz) on vdev instead of the board's rate: `test_motor_real_no_motor`,
  `test_motor_pool`, `test_h723_shared_timer`, `test_aux_bus_bench` and `test_model_parity`. So do vdev's own cases of the motor, servo, aux and IMU.
- **Plan:** [phase-sim5.md](phase-sim5.md)

## SIM6 — Fault catalog

- **Scope:** `tools/faults.py`, the format and its check ([design §10](design.md#10-fault-catalog), D-36); the job for PRs, the nightly job and its issue;
  the first entries: PR-6 and PR-7 of the audit, and faults for three cases of core services that native tests cover.
- **Depends on:** SIM2.
- **Gate:** `ci:full` once, for the new jobs.
- **Acceptance:** tests of the tool: a fault that survives, a build error, a text that matches twice, a test that fails without
  the fault, and a run that is cut off each give the right answer and leave the checkout untouched. A PR that touches nothing in the catalog spends
  no time on it. The nightly run fits in 60 min.
- **Part 2** (the user's PC, `/bench-run`, no board): a native and a vdev entry on Windows, and a run that is cut off (D-53).
- **Plan:** [phase-sim6.md](phase-sim6.md)
- **Notes from earlier phases:** SIM8 (D-50): the three faults of its [plan](phase-sim8.md#part-1-cloud-session) (storage, OTA, crash counter) become entries, each with its
  QEMU test. The phase of the two that merges second adds them.

## SIM7 — Motor, encoder and SPI in vdev

- **Scope:** [design §9](design.md#models-for-both-boards): models behind the motor and SPI seams; servo, I2C errors and simulated aux by board; vdev
  takes the list of `module_catalog`; noise and drift for the simulated IMU sensors and the full IMU checks on vdev (D-46); the motor, encoder and SPI cases of the HIL suite run on vdev for both profiles.
- **Depends on:** SIM3.
- **Gate:** affected CI jobs.
- **Acceptance:** `EXPECTED_UNREGISTERED` is empty for vdev. S3-10, S3-11, S3-15, S3-17, H7-05 and H7-06 run on vdev with the bodies of the bench,
  and the full IMU checks for both sensors. Each rule of a model
  names its source and has a test that breaks it. A layout with `bus.spi`, `link.aux` and an aux motor reaches its target.
- **Notes from earlier phases:** SIM1d: `_conformance.py` gives the dropped phase D2 of `hil_automation` as the reason for skipping the full IMU
  checks. On vdev the checks run here; for a bare board the skip gets a new reason. SIM4a: in vdev's `CMakeLists.txt` `drivelink_link` stays the first library,
  because libdrivelink has another `drivelink/link.hpp`.
- **Order:** the HIL cases wait for hw_tests T8 on `main` (D-67).
- **Part 2** (the user's PC, `/bench-run`): the Windows build, then the changed cases and the parity case on the bare S3 and the bare H723 (D-68).
- **Plan:** [phase-sim7.md](phase-sim7.md)

## SIM8 — The S3 image in QEMU

- **Scope:** a CI job with Espressif's QEMU ([trial T-1](audit-external-tools.md#t-1-s3-in-espressifs-qemu)): `hardware_smoke`, `capture_smoke`,
  `ota_smoke` and the crash loop into safe mode, on the images of the firmware job. The archive is pinned by its checksum. One command
  runs the same in WSL or a container. A page on what a pass doesn't show.
- **Depends on:** SIM2.
- **Gate:** `ci:full` once, for the new job.
- **Acceptance:** the four tests pass 10 times in a row in CI. The median CI time stays within D-10. A fault planted in the ESP-IDF code
  of storage, one in OTA and one in the crash counter each fail the job.
- **Plan:** [phase-sim8.md](phase-sim8.md)

## SIM9 — Proofs for the first four areas

- **Scope:** catalog entries for the behavior of the cases about core services, IMU, wire library and catalog: S3-01 to S3-03, S3-05 to S3-08, S3-14,
  S3-16 and H7-04, and for S3-04 and S3-24, which these areas selected when they were planned (D-15). D-87 adds the portable part of S3-20, S3-23 and the parity case, and
  names S3-19 and S3-27 as staying on hardware. The raw smokes of S3-02 to S3-05 and S3-24 also run on vdev (D-88). Missing tests are written. The history half goes through the
  defects of [HW §6](audit-hardware-tests.md#6-defects-that-hardware-found).
- **Depends on:** SIM4b, SIM5, SIM6.
- **Gate:** affected CI jobs.
- **Acceptance:** `faults.py cover` finds no behavior of these cases without an entry, a Keep part aside, which is named. Every past defect in
  these areas has an entry or its reason. The user has seen the list of what stays unproven.
- **Notes from earlier phases:** SIM6: `cover` counts behaviors (D-52). The cases of these areas are in `tools/faults/cases.yaml`, most without behaviors yet: break them down first.
  SIM4a: the first entries of the area `safety` are the faults in `core_link.cpp` (PR-4 and PR-5).
  SIM4b: FC-CORE-05 to FC-CORE-19 are faults in the diagnostics reporter, `diag.cpp` and the counters of link errors. Their `covers` is empty, because the hardware cases that read
  diagnostics have no behaviors in `cases.yaml` yet: fill it in when they are broken down.
- **Plan:** [phase-sim9.md](phase-sim9.md)

## SIM10 — The new bench rule

- **Scope:**
  - [Design §11](design.md#11-the-new-bench-rule): the field in T10a's area table, `hil.py`, the wording in the root `CLAUDE.md` ("Hardware checks" and the bare-board line under "What a session runs"), `docs/development.md`,
    `docs/bench.md`, the agent workflow and the skills `/phase`, `/bench-run`, `/change` and `/review-pr`.
  - [Design §12](design.md#12-full-bench-run-on-main): the count, the nightly issue, `hil.py list`, the procedure in `docs/bench.md`.
  - **Part 2** (bench PC, `/bench-run`): the first full bench run, on the commit of `main` that the PR is based on. Then the four areas become free.
- **Depends on:** SIM9, hw_tests T10a.
- **Gate:** affected CI jobs. **Bench:** S3 and H723, the fixture and the wired pair as they stand. **User:** the yes for each wired run and for each of the four areas.
- **Acceptance:** over the 53 PRs of the baseline the tool frees the PRs of scenario A of the [audit](audit.md#4-how-far-the-main-measure-can-go), and each difference is
  explained. Tests: each of these keeps the run: a safety file, a platform file, an option in a build file,
  `watchdog.cpp` taken out of the H723's build file, a new build file, a component's Kconfig, a changed `disarms` flag in `diag_codes.yaml`, a file of the FreeRTOS kernel and an unknown path. A new description in `diag_codes.yaml` doesn't. The count is right with a full run, without one and with a failed one.
  The full bench run has passed as §12 says.
- **Plan:** [phase-sim10.md](phase-sim10.md)
- **Notes:** any check that a later phase defers under D-4 closes with a full bench run.
- **Notes from earlier phases:**
  - SIM6: `tools/faults/cases.yaml` names the area of each case, since T10a's table didn't exist then. Take the area from that table, and drop the field.
  - hw_tests T10a: the table is `tools/hilrun/areas.toml` ([keys](../../tools/hilrun/README.md#code-areas)), and `areas.py` refuses an unknown key, so
    the new field joins the class `Area` there. The four areas are "Core services", "IMU", "Wire library" and "Catalog and mocks", each with its
    `portable` paths apart. Folders in `portable` also hold build files and Kconfig, which the new rule treats as platform.
    The safety list is the areas "Core link", "Core safety", "H723 loop timing", "H723 build", "S3 update", "H723 loader", "H723 watchdog and startup", "Motor cutoff" and "Servo cutoff",
    with the aux's part in "Aux link of the main" and "Aux firmware". Aux update service and codec are in "Aux link of the main".
  - SIM9: what a case shows beside its entries is its `keep` in `tools/faults/cases.yaml`; `faults.py cover AREA` prints it. An area that becomes free gives up exactly these parts until the next full bench run.
    The full bench run is also the first one on a board of the raw smokes since their scripts learned to speak to vdev (`firmware/test/uart_comm/`), and of the stricter S3-20, which reboots once more.
    HD-13 has no entry: only the H723's build refuses its stack frame, so the firmware jobs are its proof.

## SIM11 — Proofs for the other portable code

- **Scope:** entries and missing tests for the portable parts of the saved layout, motor and encoder, pins with pin drive, bus modules and
  host link. The aux part follows in SIM12b (D-44). Servo, OS layer, key-value stores and pin tables stay on the bench (D-98, D-99, D-101).
  So do host link and the bus modules with the ROM recovery (D-102). Each area that has its proofs is marked free with the user's yes. An area that fails stays on the bench, with the reason.
- **Depends on:** SIM7, SIM10.
- **Gate:** affected CI jobs. No full bench run may be overdue.
- **Acceptance:** as SIM9, for each area. HD-27 has its cause (D-100), so S3-09 can go. The count over the baseline's PRs is compared with the 16 and 18 PRs of [design §14](design.md#14-effect-of-each-phase).
- **Plan:** [phase-sim11.md](phase-sim11.md)
- **Notes:** if the proofs exceed one PR, it splits by area.
- **Notes from earlier phases:** SIM7: these have a HIL case on vdev, as both mains, that can fail for a fault: the cutoff, the duty cap and the pools of units of the motor and encoder
  (`test_motor_real_no_motor`, `test_motor_pool`, `test_h723_shared_timer`), polarity, velocity, position and watchdog with a turning motor (`test_motor_real_vdev`), the servo
  (`test_servo_vdev`), the bus masters without a device (`test_aux_bus_bench`), `link.aux` over the real `bus.spi` (`test_aux_spi_vdev`) and both IMU sensors (`test_imu_vdev`, `test_imu_noise_vdev`).
  The rules of the models have native tests (`host-vdev-models`); a fault in a model proves nothing about the firmware.
  SIM9: try each fault once against the body of the hardware case that its entry covers, on vdev. 16 of 81 passed unseen there at first: the case asked only for the device's answer,
  the host library refused before the device did, or a second barrier or a mock hid the fault. In S3-20 the case itself was too lenient. Such an entry gets another fault or a stricter case, or an empty `covers` with the reason. Run the cases of several faulty
  vdevs at the same time; only the builds have to follow each other.

## SIM12 — Aux in the simulation

### SIM12a

- **Scope:** an aux layout on `bus.sim` in the agent and ROS tests, with the checks that the cases `agent` and `ros` of the old aux script make
  (AX-20, D-32): instances visible, a cut link reported, recovery.
- **Depends on:** SIM2.
- **Gate:** affected CI jobs, the ROS job included.
- **Acceptance:** each check of the two old cases has its counterpart, listed in the PR. A fault planted in the report of a lost link fails both tests.
- **Notes:** hw_tests T12 removes the script's two cases after this phase.
- **Plan:** [phase-sim12a.md](phase-sim12a.md). Both tests had an aux layout already; the plan adds what was missing on it (D-69).

### SIM12b

- **Scope:** late, malformed and cut replies and a cut in one direction in `bus.sim` (D-30); the transfer time of the bus; the aux's link task (`link_runner.cpp`) in native tests; entries for AX-03, AX-05, AX-06, AX-09 to AX-11, AX-14 and AX-17.
  Then the portable aux code becomes free with the user's yes (D-44). For the link task the FreeRTOS header of SIM4b grows by the handle of the running task and the notifications that
  `transport.hpp` gives, and the runtime gets a native `port_impl.hpp`.
- **Depends on:** SIM11 (and with it SIM4b, SIM5 and SIM6), hw_tests T10b.
- **Gate:** affected CI jobs.
- **Acceptance:** the device-side pass criteria of the malformed and cut replies in `aux-fixture-timing` and `f411-aux-timing` are tests with entries, and those
  parts leave the checks with the user's yes. Which wired cases a PR of aux code no longer needs stands in the area table.
- **Notes from earlier phases:** SIM11: the portable code of `link.aux` and the bus modules has entries for S3-15 only, which has no device on the bus. What needs an aux is in `bus.yaml` with an
  empty `covers`: the ROM's clock, BOOT0, the claim of the bus, the reply window after an abort. Give these entries their wired cases once the table has them. `bus_i2c.cpp`, `bus_spi.cpp` and `rom_access.hpp` stay on the bench because of the ROM recovery (D-102).
  The aux firmware also builds `cascade`, `pid` and `velocity_estimator`, which are in the free area "Motor". The tool has never named an aux check for them: decide here whether they need one.
- **Notes:** the frame faults and the link task don't need T10b. If it comes late, they can go first as a phase of their own.

## SIM13 — Hardware rules for the STM32 drivers

- **Scope:** rules of order and waiting from RM0468 and RM0383 in the register shims, beginning with those that PR-1 to PR-3 broke; tests of the code that joins drivers and modules
  (`bus_master`, `motor_hw`, `servo_hw`; SF-08); a late poll in the NOR test (HD-10) and an encoder input that settles (HD-11).
- **Depends on:** SIM6.
- **Gate:** affected CI jobs.
- **Plan:** [phase-sim13.md](phase-sim13.md).
- **Acceptance:** PR-1 to PR-3 fail as catalog entries, PR-2 with a fault that breaks the manual's rule (D-74). Each rule names its section in the manual. The three joining files are compiled and run in a test.
- **Notes:** code_duplication/D-58 keeps the four I2C masters apart; the shims may share rules, not the drivers.

## SIM14 — Renode, go or no-go

- **Scope:** the H723's loader and update in Renode ([trial T-2](audit-external-tools.md#t-2-h723-in-renode)) as a CI job on trial: install, rollback, an interrupted install and rollback, a crashing and a hanging app, and the hold after three failed starts (D-105).
  Each own model is checked against the manual, and against runs of the boards that exist already.
- **Depends on:** SIM13.
- **Gate:** affected CI jobs. The new job runs on the PR on demand; if it is kept, it becomes nightly and isn't required.
- **Plan:** [phase-sim14.md](phase-sim14.md).
- **Acceptance:** a table for the user: lines of own models, days of work, false alarms, faults found of the eight planted in loader, flash and NOR code (D-104), and which of H7-R2 to H7-R4, H7-R6 and BX-09 could change class.
  **Go** needs at least six of the eight found, no false alarm in 14 runs on fixed commits within the PR (D-45), and the user's yes to keep the models before the merge. Otherwise the
  code leaves the branch, and only the result merges.
- **Notes from earlier phases:**
  - SIM13: the rules with their RM0468 sections are in the [README of the register models](../../firmware/test/native/tests/stm32_model/README.md). Own Renode models of the DMA or OCTOSPI can be checked against
    the same sections. The native model has no OCTOSPI, no flash controller and no boot.
  - SIM13: the catalog's area `stm32` has a NOR fault (FC-STM32-04). Its test had polled in time until SIM13, because the fake flash stalled the wrong status read. See a planted fault fail before you count its test.

## SIM15 — Count again

- **Scope:** every measure of [design §4](design.md#4-measures) with the audit's scripts and that of the [bench length](bench-length.md), over the first 30 firmware PRs after SIM11. Targets and limits of [§13](design.md#13-targets-and-limits) met or not, with the reasons.
  The user decides what follows, or that the initiative is finished.
- **Depends on:** SIM11, and 30 merged firmware PRs.
- **Gate:** documents only.
- **Acceptance:** each number can be counted again from its rule. Each escaped defect is examined.
