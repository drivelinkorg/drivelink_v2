# Hardware tests — Roadmap

[Design](design.md) · [Decisions](decisions.md) · [Status](status.md) ·
[Workflow](workflow.md) · Audit: [findings](findings.md), [inventory](test-inventory.md).

One PR for each phase. **Bench** names the boards and where the user is needed ("user").
**Coverage** says how the phase proves that nothing was lost. `ci:full` is not needed
unless a gate names it.

## Order

At most three sessions at once. A phase starts when the phases it depends on are merged.

| Wave | Phases |
|---|---|
| 1 | T1, T2, T3 |
| 2 | T4 |
| 3 | T5, T6 |
| 4 | T7, T8, T9a, T10a |
| 5 | T9b1, T14 |
| 6 | T9b2, T19 |
| 7 | T10b, T11 |
| 8 | T13a, T13b, `static_analysis` Q8 |
| 9 | T12, T15, T20 |
| 10 | T17, T18, T21 |

- **Outside wait:** Q8 also depends on Q7b to Q7e of `static_analysis`. T12 and T18 wait with
  it; the other phases don't.
- **Boards:** only one session at a time uses a board; the locks refuse the second. Sharing a
  board: T2 and T3 (H723), T5 and T6 (S3, H723), T8 and T9a (H723), T9b1 and T14 (H723), the
  phases of wave 8, T12 and T15 (H723).
- T5 merges before T6, which renames the suites that T5 adds to. Both are built on T4's branch at the
  same time (D-71).

**Bench visits of the user**

| Visit | For | Then usable by |
|---|---|---|
| 1. The ST-Link on the H723, then on the F411, where it stays (D-94). With a second one: both boards wired | T3 | all later phases |
| 2. Harness A, with the fixture's reset, SDA and SCL lines in one go, by the pin plan of T9a | T9b2 | T11, T13a, Q8, T15, T17 |
| 3. S3 on the fixture beside the H723 | T14 | – |
| 4. Attended cases without a motor | T13b | – |
| 5. Harnesses B and C, with pull-ups for I2C at 400 kHz | T12 | T17 (C), T18 |
| 6. Motor, servo and supply | T18 | – |

## T1 — Lock fix and bench rules

- **Scope:**
  - `aux_hil_bench.py` takes the lock and checks the recovery record of the selected main,
also for `--restore` (HWT-07, issue #511). With an F411 aux it also takes the F411's own
    lock, so that `bench_fw.py f411` can't flash it during a run.
  - The recovery hint no longer crashes when the H723's port was never resolved (#437);
    `aux_bus_bench.py --main h723` uses the configured inventory (#494).
  - The rules of D-1 to D-3 and D-13, D-14 in `docs/bench.md`, the root `CLAUDE.md` and the
    `/bench-run` and `/phase` skills, with the wording reported in #433. Until T9a the wiring
    question stays per run; the present rule for the S3 fixture is written down clearly.
- **Depends on:** nothing.
- **Gate:** offline tests that fail on the old lock behavior, for a run and for `--restore`.
- **Bench:** none.
- **Coverage:** no case changes.
- **Plan:** [phase-t1.md](phase-t1.md)

## T2 — Causes of the unstable cases

- **Scope:** find and fix the causes of #419 (H723 stack test after an OTA boot), #420 (mock
  motor setup on fresh S3 boots) and #493 (servo park loop). A limit changes only with a
  measured reason (D-46). The report counts reruns for each case over the kept runs.
- **Depends on:** nothing.
- **Gate:** the failure is reproduced on demand and gone after the fix. Where it can't be
  reproduced, enough clean runs for the observed rate at 95 % confidence: about 65 boots for
  #420 (2 failures in 45). Otherwise the issue states the cause and why it stays. A cause in the firmware that needs a design goes to the
  user.
- **Bench:** S3 and H723, nothing wired to them. No user.
- **Coverage:** the assertions of the three cases stay or get stricter.
- **Plan:** [phase-t2.md](phase-t2.md)

## T3 — ST-Link

- **Scope:**
  - The shared SWD module: probe by chip ID, double read, locks, refusals (design §9; D-13,
    D-27, D-51).
  - `bench_fw.py f411` through ST-Link as the default, ROM DFU as an option (D-24).
  - H723 rescue as the last step of `hil.py recover`; the register and crash dump when a
    board stops answering.
  - `pin_drive_bench.py` uses the module. Its serial-number options go.
  - Bench measurements M1 to M5 of the [open questions](open-questions.md). SWD rules and wiring in
    `docs/bench.md`.
- **Depends on:** nothing.
- **Gate:** 20 flash and verify cycles for each board without an error at the chosen speed; a
  write with the other board's ID is refused, and so is a search while one of the boards is
  locked, and any connection with a supply declared and no yes; a rescued H723 passes `bare` with its layout;
  the effect of a 10 s halt on the watchdog is recorded for each tool.
- **Bench:** H723 and F411, with one probe that is moved once (D-94). **User:** wire SWDIO, SWCLK and GND to the
  H723, and move them to the F411 when asked. What needs two probes at once is the open check
  [stlink-two-probes](../hardware-checks/stlink-two-probes.md).
- **Coverage:** one ROM DFU flash of the F411 runs in the same session, so that the path keeps
  its evidence.
- **Plan:** [phase-t3.md](phase-t3.md)

## T4 — Board adapter

- **Scope:** the adapter of design §3 for the S3 and the H723, from existing code;
  `conftest.py`, the runner and the case files use it. Markers name capabilities. The
  made-up third board and the coverage ledger (design §13) as offline tests. No case is
  added to a board and no suite name changes. ST-Link isn't part of it: T3 adds its rescue to
  `recover`, and whichever of the two merges second fits them together.
- **Depends on:** T2.
- **Gate:** the offline harness tests pass with no change of what they assert; no case file
  names a board kind outside capability cases; both boards give the same verdicts for the
  same cases before and after.
- **Bench:** S3 `bare-bench`, H723 `bare` and `recovery`, each with the old and the new
  code on the same firmware. No user.
- **Coverage:** the ledger is generated from the old markers and equals the new ones.
- **Plan:** [phase-t4.md](phase-t4.md)

## T5 — Safety on the H723, OTA on the S3

- **Scope:**
  - H723 `fault` image in the runner: stall, crash record, watchdog reset and safe mode with
    the S3's bodies (HWT-04).
  - The startup images `selftest`, `starve`, `late-start` and `tim5-stall` as cases: verdict
    from the crash record, or the fixture's LED read where the app can't answer.
  - The arm, disarm and timeout smokes on the H723.
  - The S3's OTA case with an image pair that the runner builds (HWT-24).
- **Depends on:** T4.
- **Gate:** each new case fails when its fault injection is left out (shown once), and passes
  twice in a row. After every case the board is back on its image and layout.
- **Bench:** S3 and H723, the H723 with the fixture's reset and LED lines (wired today).
  **User:** the wiring question for the LED and reset lines.
- **Coverage:** adds only. Closes `h723-loop-starvation` and the startup part of
  `h723-loader-hardware`.
- **Plan:** [phase-t5.md](phase-t5.md)
- **Notes from earlier phases:**
  - T4: a case reaches the H723 when its line in `[gaps.h723]` of `coverage.toml` goes. The
    H723's `crash` build becomes the image `bench` of its adapter (D-65), with a `bench` row in
    its stack baseline and in `stack_images`.
  - T4: `Client` in `smoke_core_firmware.py` keeps one serial handle. On the H723 the port
    vanishes at each reboot, so it must open the port again (D-66). `open_cdc` in
    `smoke_h723_cdc.py` opens it without DTR.
  - T4: `hil.py list h723 --changed` doesn't match `coverage.toml` or a shared case file such as
    `test_core.py` before T10a. Name the H723 group in the PR when a gap goes.

## T6 — Names, list and events

- **Scope:**
  - Targets and groups (design §4) in place of the suites, in code, docs, skills and CI
    callers, without aliases (D-19).
  - `list`, `list --json`, `run --events` with questions and answers, stop with restore,
    `--failed`, `recover` that finds the run itself, last passed run for each board and group.
  - Attended cases as D-49 says: `--attended`, and who may answer.
  - `all` runs one board after the other (D-37).
  - Removed: `--build-host`, `--ci-result`, `release-check` and the scheduled bench in docs and
    tests (D-43). The board is looked for before anything is built.
- **Depends on:** T4, T5 (merges first, D-71).
- **Gate:** a table in the PR maps every old suite and case to its new group. A run stopped at
  three points restores the board. Offline tests: `--ids`, `--failed`, `--changed` and
  `everything` start no attended case without `--attended`, and an answer from an agent or a
  plain event client is refused. The event stream is described in `host/test/hil/README.md`.
- **Bench:** S3 and H723, nothing new wired. **User:** retire the private repository from the
  list in the PR: `HIL_NIGHTLY_ENABLED` off, service removed, App key revoked, open PR closed,
  repository archived.
- **Coverage:** the ledger doesn't change. The checks `s3-scheduled-nightly` and
  `two-board-dispatch` are deleted as obsolete (D-43).
- **Plan:** [phase-t6.md](phase-t6.md).
- **Notes from earlier phases:** `hil.py reruns` (T2) counts by node ID, so a renamed case
  starts again at zero.

## T7 — VS Code extension

- **Scope:** the extension of design §10: tree, run, changed, failed, everything,
  stop, live results with the failing line, dialogs for wiring, long runs and attended steps,
  status and recover. "Run long" needs `--long` from T8 (D-93). Setup text in
  `docs/development.md`; a `doctor.py` hint. A CI check for types and tests, which also runs the
  extension in a real VS Code (D-92).
- **Depends on:** T6.
- **Gate:** its tests pass against recorded event streams, `ci:full` for the new check. By hand:
  a single case, a group and a stopped run on one board, and the 5 minute question.
- **Bench:** one main, nothing wired. **User:** accept the extension once and try it.
- **Coverage:** a test compares the tree with `list --json`.
- **Plan:** [phase-t7.md](phase-t7.md)
- **Notes from earlier phases:**
  - T6: the event format, the answers and the stop are in `host/test/hil/README.md`. A recorded stream
    of a whole run with both kinds of question is `tools/tests/hil/events.jsonl`; a test keeps it current.
  - T6: start a run with `--events --client vscode`. With another name, `--attended` is refused.
  - T6: `list --json` and the stream each have a version number. The IDs in both are what `--ids` takes.

## T8 — Shared cases on both mains, and depth

- **Scope:**
  - The remaining shared cases on the H723: `core`, `buses`, command sources, GPIO
    conformance, mock motor, capture, test generator (D-22).
  - Clock cases of 75 s idle and 75 s traffic on both, `--long` for 180 s (D-32). Of T7 and T8, the PR that
    merges second adds the profile "Run long" to the VS Code extension (D-93).
  - The generic image with its own set (D-33); the UART app by selection (D-34); the duplicate
    placement case only on vdev (HWT-29).
  - `h723_conformance.py` goes.
  - Free pins for the H723's cases for an aux bus without a peer and an absent IMU (D-53, D-80).
  - OTA on the H723 with image B (D-83), and the full-only marker (D-81).
- **Plan:** [phase-t8.md](phase-t8.md).
- **Depends on:** T5, T6.
- **Gate:** the ledger's parity table has no unexplained gap. Each limit that differs between
  the boards has its reason. New cases pass twice on the H723. Both groups `everything` are
  timed.
- **Bench:** S3 and H723, nothing new wired. **User:** look at the TFT header and the new pins once, and a yes
  for the timed `everything` runs.
- **Coverage:** one `--long` run on each board beside the 75 s runs, with the same verdict.
- **Notes from earlier phases:**
  - T4: the gaps marked T8 in `host/test/hil/coverage.toml` are the list of this phase, on both
    boards. `HIL-OTA` is among them: `ota_smoke.py` stages an S3 image, so the H723 needs its own
    pair or the gap a lasting reason.
  - T4: `HIL-STACK-NORMAL` and `HIL-STACK-BENCH` need `two-cores`, because their body also checks the
    placement. The H723's twin was `HIL-H723-STACK`, retired in T8.
  - T4: `test_h723.py` and `test_h723_pins.py` leave `BOARD_FILES` in `test_markers_unit.py` once
    their cases have merged.
  - T4: `hil.py list h723 --changed` doesn't match `coverage.toml` or a shared case file before
    T10a. Name the H723 group in the PR when a gap goes.
  - T10a: a new or renamed ID also joins the areas of `tools/hilrun/areas.toml` whose code it checks. `test_areas.py` names
    what is missing. A case that comes to the H723 is in the areas of its ID already.
  - T4: the limits of design §3 (stack floor, tolerances, timer width) aren't in the adapters yet.
    They move there with the shared case that needs them.
  - T5: `HIL-LOOP-ATTRIBUTION` is a shared case with a gap for the S3. Check first that the S3's
    watchdog record names the stalled loop.

## T9a — Harness entries and wiring confirmation

- **Scope:**
  - First step: the pin plan of the fixture for T11, T15 and T17 together, with `hil_automation`
    D (design §12). The user agrees to it before anything is wired.
  - Harness entries in the inventory, and the wiring confirmation of design §6 (D-11, D-12,
    D-40, D-48, D-52), with its dialog data for the extension.
  - Unwired cases are refused on pins of a wired harness, on both mains (D-53).
  - The existing fixture harness uses all of it. `--confirm-pins` goes.
- **Depends on:** T6.
- **Gate:** offline tests: no wired case starts without a confirmation, with an expired one or
  after a changed declaration; confirming a harness withdraws those that share a board or the
  fixture; recovery works after a confirmation has ended. The group `measured` runs twice on
  one confirmation.
- **Bench:** H723 and S3 on the fixture, as wired today. **User:** confirm once.
- **Coverage:** no case changes.
- **Plan:** [phase-t9a.md](phase-t9a.md)
- **Notes from earlier phases:** T6: `--confirm-pins` guards every wired case on both mains, in the runner
  (`WIRED_REASON` in `tools/hilrun/selection.py`) and in direct pytest (`conftest.py`). The report holds it
  as `run.confirm_pins`.

## T9b — Pairs in the runner

Split in two (D-95).

### T9b1 — Two boards in one run

- **Scope:**
  - An entry for each aux in the bench file; `[boards.aux]` goes (D-96).
  - Pair targets such as `h723+f411:spi` in `list`, `run`, `--ids`, the history and the ledger.
  - Two boards in one run: locks, preflight, recovery and restore (design §7). The F411's image is built and
    flashed by the runner (D-99).
  - One case that needs no wire between the boards: the F411 boots the image that was flashed.
- **Depends on:** T3, T9a.
- **Gate:** a run that is killed after the aux flash is recovered on both boards.
- **Bench:** the new case for the F411 on `spi` and on `i2c`, and the killed run. No line of harness A is needed.
- **Coverage:** the ledger gains the new case; no other row changes.
- **Plan:** [phase-t9b1.md](phase-t9b1.md)

### T9b2 — The traffic cases

- **Scope:**
  - `steady`, `hello` and the disarmed `closed-loop` as cases for H723 × F411 on both buses and
    H723 × S3 on I2C. Device verdict apart from the waveform. On I2C `steady` and `hello` run at 400 kHz and
    `closed-loop` at 100 kHz (D-100). The S3 aux keeps the run with a 3072-byte stack.
  - `hello` starts its session by a change of a drive level (D-97), and `closed-loop` runs without the motor lines (D-98).
  - The S3 aux built, flashed and recovered by the runner. Times in every report.
- **Depends on:** T9b1.
- **Gate:** each case runs once through the old script and once through the runner on the same
  firmware, with the same device results.
- **Bench:** harness A. **User:** wire and check it once, with the S3 aux and the fixture's reset, SDA and SCL
  lines; confirm. The fixture's firmware keeps the new pins as inputs until T11 and T15.
- **Coverage:** the ledger gains the aux cases with their old names. The H723 rows of
  `aux-closed-loop-disarmed` are done except the S3 aux on SPI and the meter reading of the four motor lines.
- **Notes from earlier phases:**
  - T8: the bare bus and IMU cases of the H723 run on pins of their own (D-80), on SPI4 and I2C2; harness A has SPI2 and
    I2C1. They run while harness A is wired, as long as the TFT header stays empty. `aux_hil_bench.py --case bare` still uses
    harness A's pins, so it is refused then.
  - T9a: harness A stands in the example bench file with `wired = false`. It holds the fixture lines of both mains (D-101),
    because two wired harnesses may not share the fixture, and takes the place of `fixture`.
  - T9a: wire the fixture's lines by the [pin plan](phase-t9a.md#the-pin-plan): `GP12`, `GP13`, `GP20` and `GP28`, each through 330 Ω.
    Flash the fixture of T9a or later first, which refuses `GP28`. Measure the released levels, and look up the pull-ups on the F411
    board and the S3 devkit.
  - T9a: `aux_hil_bench.py` still asks for each case. A pair case in the runner uses the stored confirmation.

## T10a — Selection by case, unwired

- **Scope:** changed paths select the unwired cases of both mains by the CI map and one area table
  (design §11; HWT-08, issue #512), with the shared host and harness code as a class of its own. The table
  starts from the areas of the [simulation audit](../simulation/audit-hardware-tests.md#5-areas) and knows
  the portable and the platform part of each (simulation/D-26). Boot, update and safety code follows
  the list of simulation/D-24. No case leaves the bench part of a PR here: the table only has the place
  where `simulation` records that, with its evidence.
- **Depends on:** T6.
- **Gate:** old and new selection compared over the last 50 merged PRs, in the PR. Every case
  that is no longer selected has a reason, and every example of issue #512 is right. A change in
  `host/cli/`, `host/libdrivelink/` or `tools/hil.py` selects cases on every board.
- **Bench:** Part 2 of the plan: the list with real times, and one unwired run of both mains.
- **Coverage:** a test fails when an unwired case is reachable by no path.
- **Plan:** [phase-t10a.md](phase-t10a.md).
- **Notes from earlier phases:**
  - simulation SIM1d: until this phase merges, no area can leave the PR bench, whatever its software tests show (D-75).
  - simulation SIM2: SIM10 adds a field to the table that frees the portable part of an area
    ([simulation design §11](../simulation/design.md#11-the-new-bench-rule)). So the table keeps the portable and the platform part of an area apart, and
    splits the safety list into core safety, S3 update and H723 loader, so that a change of the monitor doesn't select the recovery cases.
    It also needs every path that a firmware build reads: vendored FreeRTOS, ST drivers, TinyUSB and littlefs and `cmake/` select nothing today. SIM10
    treats an unknown path as a bench run (simulation/D-43).
    By [an estimate](../simulation/design.md#13-targets-and-limits) this phase alone takes the median from 29 to 11 bench minutes for a PR.

## T10b — Selection for pairs, and evidence

- **Scope:** the wired pairs and the cases that T8 and T9b2 add join the table of T10a. `prune` for raw
  folders (D-44).
- **Depends on:** T8, T9b2, T10a.
- **Gate:** as T10a, for the added cases.
- **Bench:** none.
- **Coverage:** a test fails when a case is reachable by no path.
- **Notes from earlier phases:**
  - `hil.py reruns` (T2), and since T6 `list` and `--failed`, read the `report.json` of the kept runs.
    Deleting a run folder takes its runs out of the counts, the usual times and the last passes.
  - T10a: a wired case joins by its ID in `cases` of the areas of `tools/hilrun/areas.toml`
    ([keys](../../tools/hilrun/README.md#code-areas)). The wired cases of the mains with the fixture are there already.
    `test_areas.py` demands an area for each case that `coverage.toml` counts on a main, so a pair's column needs the same test.
  - T10a: `areas.BUILDS` names the CI builds of each main. A pair adds the builds of its aux (`aux-f411`, `aux-s3`), and the
    area "Aux firmware" then gets cases in place of its reason and its check by hand.
  - SIM10: a [full bench run on `main`](../../docs/bench.md#full-bench-run-on-main) holds no pair (simulation/D-94). With pairs in the
    runner, `tools/hilrun/full_bench.py` has to demand them: `refusals`, and the text "No main and aux pair ran" of `row`.

## T11 — Bench actions and the other aux cases

- **Scope:**
  - The interface of design §8 with fixture, ST-Link, main and person.
  - The cases `reset`, `watchdog`, `link-loss`, `reject`, `peer`, `pair`, `boot`, `hold`, `update`,
    `recover` and the F411 hang image, for the pairs of design §7.
  - `sda-held`, `sda-release`, `scl-held`, `i2c-abort` and `request-cut` as attended cases, with
    the person as provider. T15 only changes the provider.
  - The F411's ROM DFU flash as an attended case (D-24).
  - The fixture's reset target for the F411. Fixture protocol: ask the user first.
  - BOOT0 of the F411 on the main's `boot0` wire.
- **Depends on:** T9b2.
- **Gate:** each replaced hand step is shown once beside the hand (design §8). The group `aux`
  runs on harness A from start to end with nobody at the bench after the confirmation, apart
  from the attended cases, which it lists and doesn't start.
- **Notes from earlier phases:** T3: the flash prompts of `aux_hil_bench.py` name ROM DFU, because
  the search for a probe takes the H723's lock, which the script holds (D-62). A provider inside
  the runner has both locks: `bench.swd.open_probe('f411')` then uses them as they are. With one ST-Link it
  stays on the F411 (D-94): a case that needs it on the H723 is reported as not run, with the board that needs it.
- **Bench:** harness A. **User:** one session for the comparison by hand and the attended cases,
  and the `boot0` wire with its pull-down.
- **Coverage:** old script and runner on the same firmware for each case. Closes
  `f411-recovery-wired-boot0`.
- **Notes:** aux_controller/D-16, aux_controller/D-21 and aux_controller/D-48 list what its phases left for here: `reject` on
  the F411, I2C `hello`, `reset`, `watchdog`, `link-loss` and `closed-loop`, and the recovery with
  BOOT0 wired. From T9a: the F411's NRST is on `GP28`, which the firmware refuses until this phase makes it a reset target.
  Measure the held levels against its [table](phase-t9a.md#levels).

After this phase `static_analysis` Q8 can run (D-16). It runs the old script once beside
the runner for the pairs of harness A (D-50), so T12 waits for it with removing the script.

## T12 — S3 main pairs, and the end of the old script

- **Scope:**
  - S3 main from the inventory in place of constants; S3 × S3 and S3 × F411 (D-30); the S3 aux on
    SPI with the H723.
  - On the S3 main also the `main-bus` cases, attended, and the cases that its open checks name.
  - The powered path of the runner: a declared supply is allowed only with `--allow-powered` and
    the user's yes (D-49), with a restore and a recovery that first turn the outputs off and ask
    for the supply to be cut. `motor`, `servo` and `reversal` move as attended cases. `agent` and
    `ros` don't move: vdev covers them once it has an aux layout in their tests (D-77).
  - Then `main`, the report and the recovery file of `aux_hil_bench.py` go (D-17). They wait for the vdev tests of
    `agent` and `ros`: if those haven't merged, the script stays for these two cases alone, and its end moves
    to the PR that brings the tests.
- **Depends on:** T11, `static_analysis` Q8. For the end of the script also the phase of `simulation` that brings
  an aux layout to the agent and ROS tests, SIM12a.
- **Gate:** the pass criteria of the four checks below. Offline tests of the powered path,
  also for a run that is killed. No document or skill names the old command line.
- **Bench:** harness B, then C with the S3 aux and with the F411, external pull-ups for 400 kHz,
  no supply. **User:** rewire in one session, confirm each, hold the lines when asked.
- **Coverage:** the ledger holds every case of the old script but `agent` and `ros`, which it lists as
  retired once the vdev tests that replace them have merged (D-77). Old and new once for the pairs that Q8 didn't compare. Closes `s3-main-aux-pair`, `h723-s3-aux-shared-runtime`,
  `s3-main-aux-i2c-400khz` and the rest of `aux-closed-loop-disarmed`. A part that can't run
  stays in its check. The powered cases first run with a supply in T18.

## T13a — The other bench programs

- **Scope:** pin drive cases, the H723 UART link steps and the GUI's OTA and link trial (D-47) as
  cases. The old command lines go.
- **Depends on:** T11.
- **Gate:** each program's steps are cases or are named in the PR with the reason.
- **Bench:** harness A, the UART jumpers, then the S3 alone. **User:** the jumpers.
- **Coverage:** ledger; old and new once on the same firmware.
- **Notes from earlier phases:** `h723_uart_bench.py` doesn't check PD8 and PD9 against the wired harness; as cases they
  follow D-53 (T9a's review).

## T13b — Attended and loader checks

- **Scope:** attended cases for K1, disarm on USB loss, power cut during an install, power-up of
  the F411, interrupted S3 writes and runner recovery. Loader and app pairing with old loaders
  written through ST-Link. The first format of a blank NOR. The checks of
  `h723-loader-hardware`: ECC guard, hardware CRC, erase timing, DWT, the NOR at 21.3 MHz, its
  NCS, WP# and HOLD# lines, a reset during the scratch erase and a littlefs compaction.
- **Depends on:** T5, T11.
- **Gate:** the pass criteria of each check that it closes.
- **Notes from earlier phases:** T3: `bench.swd.open_probe('h723')` and `Probe.program` write an old
  loader. An app or loader written that way passes the update journal by, as over DFU. With one ST-Link the
  user moves it from the F411 to the H723 for these checks (D-94). The rescue of an H723 whose loader is
  missing is the open check `h723-rescue-loader`. `h723-runner-recovery` needs the probe off the H723, because
  `recover` would otherwise rescue the board.
- **Bench:** H723, F411 and S3, no supply. **User:** the attended cases in one session. The blank
  NOR wipes the saved layout: record it and ask first.
- **Coverage:** adds only. Closes `h723-loader-pairing`, `h723-install-power-cut`,
  `h723-runner-recovery`, `h723-rescue-loader`, `s3-interrupted-runs`, `h723-loader-hardware` and
  `h723-blank-nor-and-iwdg` (its option-byte part is dropped, D-13). What can't be run stays in
  its check.

## T14 — One fixture suite

- **Scope:** `test_fixture.py` and `test_h723_fixture.py` become one module on the adapter, with a
  channel map and limits for each board (D-23). The H723 clock case counts session time
  (HWT-09). A trial that runs both mains at once (D-37).
- **Depends on:** T8.
- **Gate:** for each measurement, old and new module on the same firmware agree within the
  resolution of the fixture. Every limit that differs has its reason. Parallel runs stay only
  if every timing metric is inside its limit in three runs.
- **Bench:** S3 and H723 on the fixture. **User:** connect the S3 to the fixture, confirm.
- **Coverage:** the old files go only after both boards are requalified. Closes
  `s3-fixture-suite` if Q8 has not.
- **Notes from earlier phases:** T4: the gaps marked T14 in `host/test/hil/coverage.toml` pair the
  `C2B-*` and `M10B-*` IDs. `C2B-RESET` has no twin on the H723. T8: the fixture cases no longer run on
  `generic` (D-82), and a wired case can't be marked `generic`. simulation SIM11: six of these cases are in `tools/faults/cases.yaml` by checklist ID and pytest node, and
  entries of `tools/faults/catalog/motor.yaml` cover them. A merged or renamed case changes both files in the same PR; `faults.py check` fails otherwise.

## T15 — The fixture holds aux lines

- **Scope:** fixture requests to hold SDA or SCL and to cut the request line, open-drain, with
  release on disconnect. A release of SDA that its firmware triggers on SCL edges, for
  `sda-release` (design §8). `sda-held`, `sda-release`, `scl-held`, `i2c-abort`, `request-cut` and
  the held-line steps of `pair` run hands-free. Fixture protocol, with the triggered release: ask
  the user first.
- **Depends on:** T11.
- **Gate:** each case beside the hand once; the bus runs 10,000 clean exchanges with the
  fixture connected and idle; a killed run releases the lines.
- **Bench:** harness A. **User:** only if a line has to be added.
- **Coverage:** ledger. Closes `f411-aux-i2c-recovery`.
- **Notes:** the cut needs a switch in the line. If the parts at hand don't allow it, the case
  stays attended and the PR says so. From T9a: SDA is on `GP12`, SCL on `GP13`, and `GP17` is kept for the switch. Held, the lines
  are at about 0.47 V by calculation, and the S3's limit is 0.83 V: measure it first.

## T16 — dropped

The fixture doesn't decode the aux buses (D-76). Timing inside the frames is left to a scope
(`aux-scope-waveforms`).

## T17 — Captured cutoff timing

- **Scope:** the time from the last valid request, a link loss or a reset to safe outputs at the aux's pins,
  and the stop or park of its servo, for the S3 and the F411 aux. The fixture's present edge capture
  measures it. For the start of the time it captures the edges of one bus line, CS or SCL, without decoding them. The
  waveform verdict of `watchdog`, `link-loss` and `reset`, "not measured" until now, comes from it.
  Malformed and cut replies are injected in the simulation instead (simulation/D-30).
- **Depends on:** T15.
- **Gate:** in `aux-fixture-timing` and `f411-aux-timing` every part that isn't marked *no phase*; in
  `h723-aux-fault-injection` the waveform limits of `request-cut`.
- **Bench:** harness A, and C for the S3 main. **User:** the capture wires, by the pin plan of T9a, and
  rewire for C.
- **Coverage:** closes those parts. The others stay open without a phase.
- **Notes:** from `hil_automation` E: a fixture message is a payload struct in wire order, its
  bytes in `test_codec.cpp` and one `answer<Request>()` line in `main.cpp`
  ([Adding a message](../../fixture/README.md#adding-a-message)). From T9a: the capture wires follow the
  [pin plan](phase-t9a.md#the-pin-plan). The aux's PWM, DIR and servo take `GP6` to `GP8` from the S3 main, as a harness of its own in the
  bench file, and the fourth state machine of `pio0` has to watch `GP13` or `GP16`.

## T18 — Powered aux acceptance

- **Scope:** the powered closed loop and the servo on the S3 and F411 aux, as attended cases, by the
  pass criteria of `aux-powered-closed-loop` and `aux-powered-servo`.
- **Depends on:** T12.
- **Gate:** both checks pass and are logged.
- **Bench:** motor with encoder, servo, supply, hardware cutoff. **User:** present throughout (D-9).
  No SWD connection without a yes while the supply is declared (D-51).
- **Coverage:** adds only.

## T19 — Debugging the STM32 boards from VS Code

- **Scope:** OpenOCD configurations, launch entries and `jtag.py`-style commands for the H723 and the
  F411 (D-25), with the watchdog behavior measured in T3. Not related to any test.
- **Depends on:** T3.
- **Notes from earlier phases:** T3: `host/test/swd_bench.py halt` measures what a halt does to the
  watchdog; the results are in its PR and in `docs/bench.md`. OpenOCD picks an ST-Link by serial number, and
  two clones may share theirs. The launch entries must work with one probe and with two (D-94): find the board's
  probe by the chip behind it (D-27), for example through OpenOCD's `adapter usb location`, and use the same way in
  `swd_bench.py halt --tool openocd`, which refuses two probes until then.
  As measured, the H723 doesn't run on after a 10 s halt with OpenOCD: its `tim5_clock` check sees the pause,
  records a watchdog crash, and IWDG1 resets the board 2 to 12 s after the resume. The F411 ran on. So the gate below
  can't pass on the H723 with OpenOCD's target file alone: settle first what a halt may do to that check. Changing the
  check itself is a safety rule and needs the user's yes.
- **Gate:** break, step and detach on both boards; the firmware runs on afterwards, and the
  reset cause is as documented.
- **Bench:** both boards. **User:** with one ST-Link, move it to the H723 and back. Two at once are part of
  [stlink-two-probes](../hardware-checks/stlink-two-probes.md) until there is a second.
- **Coverage:** none affected.

## T20 — Panel: Python and vdev tests

- **Scope:** the extension shows the Python tests (unittest and pytest) and the HIL cases on
  vdev, case by case (D-42).
- **Depends on:** T7.
- **Gate:** the panel's list equals what the `tools`, `hil-unit` and `host-hil-vdev-*` checks run.
- **Bench:** none. **Coverage:** CI commands don't change.
- **Plan:** [phase-t20.md](phase-t20.md).

## T21 — Panel: C++ tests

- **Scope:** the doctest cases of the native programs and the Qt Test functions of host and GUI, case
  by case, built through the existing presets (D-42).
- **Depends on:** T20.
- **Gate:** the panel's list equals the programs' own case lists; a failing case shows its line.
- **Bench:** none. **Coverage:** CI commands don't change.

## Findings

| Finding | Where |
|---|---|
| HWT-01 | T5, T8 |
| HWT-02 | T4 |
| HWT-03 | T14 |
| HWT-04 | T5 |
| HWT-05 | T9b, T11, T12 |
| HWT-06 | T9b, T12 |
| HWT-07 | T1 |
| HWT-08 | T10a, T10b |
| HWT-09 | T8, T14. The 35 s windows stay: no evidence that shorter is enough (D-34) |
| HWT-10 | Not done: process starts cost about 5 %, and both guards have a purpose (D-34) |
| HWT-11, HWT-12, HWT-29 | T8 |
| HWT-13 | T6, T9b, T13a |
| HWT-14, HWT-15 | T3, T19 |
| HWT-16 | T3 (flash), T11 (reset) |
| HWT-17 | T15 and T17; injected replies in `simulation` (D-76). Power cuts stay by hand (D-45) |
| HWT-18, HWT-19 | T6 |
| HWT-20 | Not done: a release needs no hardware evidence (D-4) |
| HWT-21 | T7 |
| HWT-22 | T1, T9a |
| HWT-23 | Not done: no second fixture (D-45). T14 tries parallel mains |
| HWT-24 | T5 |
| HWT-25 | T6 (list, last passed), T9b (one report format), T10b (pruning) |
| HWT-26 | T1, T3, T6: each updates its documents |
| HWT-27 | T13a for two GUI functions; the rest is listed only (D-47) |
| HWT-28 | T1 (#437), T2 |

## Open hardware checks

Those that name a phase here carry it in their front matter
(`python tools/hwchecks.py list --phase hw_tests:T12`). The others wait for equipment that
this initiative doesn't bring: motor and GUI motor checks, sensors, scope, Pi, robot, other
boards; `uart-pin-change` stays with `hil_automation` D, and the `q*` checks with Q8.
