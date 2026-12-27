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
| 4 | T7, T8, T9 |
| 5 | T10, T11, T14 |
| 6 | T12, T13, T19, then `static_analysis` Q8 |
| 7 | T15, T18, T20 |
| 8 | T16, T21 |
| 9 | T17 |

Only one session at a time uses a board; the locks refuse the second. In wave 1 T2 and T3
share the H723, in wave 4 T8 and T9 do.

**Bench visits of the user**

| Visit | For | Then usable by |
|---|---|---|
| 1. SWD wires to the H723 and the F411 | T3 | all later phases |
| 2. Harness A, with the fixture's reset, SDA and SCL lines in one go | T9 | T11, Q8, T15, T16, T17 |
| 3. S3 on the fixture beside the H723 | T14 | T13 |
| 4. Harnesses B and C | T12 | T18 |
| 5. Motor, servo and supply | T18 | – |

Attended cases of T13 need the user too. They are grouped with visit 3.

## T1 — Lock fix and bench rules

- **Scope:**
  - `aux_hil_bench.py` takes the lock and checks the recovery record of the selected main,
    also for `--restore` (HWT-07, issue #511).
  - The recovery hint no longer crashes when the H723's port was never resolved (#437);
    `aux_bus_bench.py --main h723` uses the configured inventory (#494).
  - The rules of D-1 to D-3 and D-13, D-14 in `docs/bench.md`, the root `CLAUDE.md` and the
    `/bench-run` and `/phase` skills, with the wording reported in #433. Until T9 the wiring
    question stays per run; the present rule for the S3 fixture is written down clearly.
- **Depends on:** nothing.
- **Gate:** offline tests that fail on the old lock behavior, for a run and for `--restore`.
- **Bench:** none.
- **Coverage:** no case changes.

## T2 — Causes of the unstable cases

- **Scope:** find and fix the causes of #419 (H723 stack test after an OTA boot), #420 (mock
  motor setup on fresh S3 boots) and #493 (servo park loop). A limit changes only with a
  measured reason (D-46). The report counts reruns for each case over the kept runs.
- **Depends on:** nothing.
- **Gate:** each case passes 20 times in a row in the situation that failed, or its issue
  states the cause and why it stays. A cause in the firmware that needs a design goes to the
  user.
- **Bench:** S3 and H723, nothing wired to them. No user.
- **Coverage:** the assertions of the three cases stay or get stricter.

## T3 — ST-Link

- **Scope:**
  - The shared SWD module: probe by chip ID, double read, refusals (design §9; D-13, D-27).
  - `bench_fw.py f411` through ST-Link as the default, ROM DFU as an option (D-24).
  - H723 rescue as the last step of `hil.py recover`; the register and crash dump when a
    board stops answering.
  - `pin_drive_bench.py` uses the module. Its serial-number options go.
  - Bench measurements M1 to M5 of the [open questions](open-questions.md). SWD rules and wiring in
    `docs/bench.md`.
- **Depends on:** nothing.
- **Gate:** 20 flash and verify cycles for each board without an error at the chosen speed; a
  write with the other board's ID is refused; a rescued H723 passes `bare` with its layout;
  the effect of a 10 s halt on the watchdog is recorded for each tool.
- **Bench:** H723, F411, both probes. **User:** wire SWDIO, SWCLK and GND to each board, and
  get the second probe onto USB. If it can't be made to appear, one probe is moved (D-27).
- **Coverage:** one ROM DFU flash of the F411 runs in the same session, so that the path keeps
  its evidence.

## T4 — Board adapter

- **Scope:** the adapter of design §3 for the S3 and the H723, from existing code;
  `conftest.py`, the runner and the case files use it. Markers name capabilities. The
  made-up third board and the coverage ledger (design §13) as offline tests. No case is
  added to a board and no suite name changes.
- **Depends on:** T2.
- **Gate:** the offline harness tests pass with no change of what they assert; no case file
  names a board kind outside capability cases; both boards give the same verdicts for the
  same cases before and after.
- **Bench:** S3 `bare-bench`, H723 `bare` and `recovery`, each with the old and the new
  code on the same firmware. No user.
- **Coverage:** the ledger is generated from the old markers and equals the new ones.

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

## T6 — Names, list and events

- **Scope:**
  - Targets and groups (design §4) in place of the suites, in code, docs, skills and CI
    callers, without aliases (D-19).
  - `list`, `list --json`, `run --events` with questions and answers, stop with restore,
    `--failed`, `recover` that finds the run itself, last passed run for each board and group.
  - `all` runs one board after the other (D-37).
  - Removed: `--build-host`, `--ci-result`, `release-check` and the scheduled bench in docs and
    tests (D-43). The board is looked for before anything is built.
- **Depends on:** T4.
- **Gate:** a table in the PR maps every old suite and case to its new group. A run stopped at
  three points restores the board. The event stream is described in `host/test/hil/README.md`.
- **Bench:** S3 and H723, nothing new wired. **User:** retire the private repository from the
  list in the PR: `HIL_NIGHTLY_ENABLED` off, service removed, App key revoked, open PR closed,
  repository archived.
- **Coverage:** the ledger doesn't change. The checks `s3-scheduled-nightly` and
  `two-board-dispatch` are deleted as obsolete (D-43).

## T7 — VS Code extension

- **Scope:** the extension of design §10: tree, run, run long, changed, failed, everything,
  stop, live results with the failing line, dialogs for wiring, long runs and attended steps,
  status and recover. First step: prove that a real extension host loads `.ts` files (D-41).
  Setup text in `docs/development.md`; a `doctor.py` hint. A CI check for types and tests.
- **Depends on:** T6.
- **Gate:** its tests pass against recorded event streams, `ci:full` for the new check. By hand:
  a single case, a group and a stopped run on one board, and the 5 minute question.
- **Bench:** one main, nothing wired. **User:** accept the extension once and try it.
- **Coverage:** a test compares the tree with `list --json`.

## T8 — Shared cases on both mains, and depth

- **Scope:**
  - The remaining shared cases on the H723: `core`, `buses`, command sources, GPIO
    conformance, mock motor, capture, test generator (D-22).
  - Clock cases of 75 s idle and 75 s traffic on both, `--long` for 180 s (D-32).
  - The generic image with its own set (D-33); the UART app by selection (D-34); the duplicate
    placement case only on vdev (HWT-29).
  - `h723_conformance.py` goes.
- **Depends on:** T5, T6.
- **Gate:** the ledger's parity table has no unexplained gap. Each limit that differs between
  the boards has its reason. New cases pass twice on the H723. Both groups `everything` are
  timed.
- **Bench:** S3 and H723, nothing new wired. No user.
- **Coverage:** one `--long` run on each board beside the 75 s runs, with the same verdict.

## T9 — Pairs in the runner

- **Scope:**
  - Harness entries in the inventory, the wiring confirmation for aux and fixture harnesses
    (design §6; D-11, D-12, D-40), and its dialog data for the extension.
  - Two boards in one run: locks, preflight, recovery and restore (design §7).
  - `steady`, `hello` and the disarmed `closed-loop` as cases for H723 × F411 on both buses and
    H723 × S3 on I2C. Device verdict apart from the waveform.
  - Aux images built and flashed by the runner. Times in every report.
  - The fixture's reset target for the F411. Fixture protocol: ask the user first.
- **Depends on:** T3, T6.
- **Gate:** each case runs once through the old script and once through the runner on the same
  firmware, with the same device results. A run that is killed after the aux flash is
  recovered on both boards. No confirmation, or an expired one: no wired case starts.
- **Bench:** harness A. **User:** wire and check it once, with the fixture's reset, SDA and SCL
  lines; confirm.
- **Coverage:** the ledger gains the aux cases with their old names. Closes the H723 rows of
  `aux-closed-loop-disarmed` except the S3 aux on SPI.

## T10 — Selection and evidence

- **Scope:** changed paths select by the CI map and one area table, for mains and pairs
  (design §11; HWT-08, issue #512). `prune` for raw folders (D-44).
- **Depends on:** T8, T9.
- **Gate:** old and new selection compared over the last 50 merged PRs, in the PR. Every case
  that is no longer selected has a reason, and every example of issue #512 is right.
- **Bench:** none.
- **Coverage:** a test fails when a case is reachable by no path.

## T11 — Bench actions and the other aux cases

- **Scope:** the interface of design §8 with fixture, ST-Link, main and person. The cases
  `reset`, `watchdog`, `link-loss`, `reject`, `peer`, `pair`, `boot`, `hold`, `update`,
  `recover` and the F411 hang image, for the pairs of design §7. BOOT0 of the F411 on the main's
  `boot0` wire. Steps that still need a hand are attended.
- **Depends on:** T9.
- **Gate:** each replaced hand step is shown once beside the hand (design §8). The group `aux`
  runs on harness A from start to end with nobody at the bench after the confirmation, apart
  from the attended cases it lists.
- **Bench:** harness A. **User:** one session for the comparison by hand, and the `boot0` wire
  with its pull-down.
- **Coverage:** old script and runner on the same firmware for each case. Closes
  `f411-recovery-wired-boot0`.
- **Notes:** aux_controller/D-16, aux_controller/D-21 and aux_controller/D-48 list what its phases left for here: `reject` on
  the F411, I2C `hello`, `reset`, `watchdog`, `link-loss` and `closed-loop`, and the recovery with
  BOOT0 wired.

After this phase `static_analysis` Q8 can run (D-16). It runs the old script once beside
the runner for each pair, so T12 waits for it with removing the script.

## T12 — S3 main pairs, and the end of the old script

- **Scope:** S3 main from the inventory in place of constants; S3 × S3 and S3 × F411 (D-30);
  the S3 aux on SPI with the H723. The bodies of `motor`, `servo`, `reversal`, `agent` and `ros` move as attended
  cases. Then `main`, the report and the recovery file of `aux_hil_bench.py` go (D-17).
- **Depends on:** T11, `static_analysis` Q8.
- **Gate:** the `pair` cases pass on harnesses B and C; no document or skill names the old
  command line.
- **Bench:** harnesses B and C. **User:** rewire twice in one session, confirm each.
- **Coverage:** the ledger holds every case of the old script. Closes `s3-main-aux-pair`,
  `h723-s3-aux-shared-runtime`, `s3-main-aux-i2c-400khz` and the rest of
  `aux-closed-loop-disarmed`.

## T13 — The other bench programs and attended cases

- **Scope:** pin drive cases, the H723 UART link steps and the GUI's OTA and link trial (D-47) as
  cases. Attended cases for K1, disarm on USB loss, power cut during an install, power-up of
  the F411, interrupted S3 writes and runner recovery. Loader and app pairing with old loaders
  written through ST-Link. The old command lines go.
- **Depends on:** T11.
- **Gate:** each program's steps are cases or are named in the PR with the reason.
- **Bench:** harness A, the UART jumpers, then the S3 alone. **User:** the attended cases.
- **Coverage:** ledger as above. Closes `h723-loader-pairing`, `h723-install-power-cut`, `h723-runner-recovery`,
  `s3-interrupted-runs` and the rest of `h723-loader-hardware`; `h723-blank-nor-and-iwdg`
  (its option-byte part is dropped, D-13).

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

## T15 — The fixture holds aux lines

- **Scope:** fixture requests to hold SDA or SCL and to cut the request line, open-drain, with
  release on disconnect. `sda-held`, `sda-release`, `scl-held`, `i2c-abort` and `request-cut` run
  hands-free. Fixture protocol: ask the user first.
- **Depends on:** T11.
- **Gate:** each case beside the hand once; the bus runs 10,000 clean exchanges with the
  fixture connected and idle; a killed run releases the lines.
- **Bench:** harness A. **User:** only if a line has to be added.
- **Coverage:** ledger. Closes `f411-aux-i2c-recovery`.
- **Notes:** the cut needs a switch in the line. If the parts at hand don't allow it, the case
  stays attended and the PR says so.

## T16 — The fixture reads the aux buses

- **Scope:** capture and decode of SPI at 10 MHz and I2C at 100 and 400 kHz, with timestamps on
  the clock of the output capture. First step: the pin plan with `hil_automation` D, agreed with
  the user; if the pins don't suffice, stop there.
- **Depends on:** T15.
- **Gate:** native tests of the decoder; 10,000 exchanges decoded without a gap at each rate, and
  their count equal to the main's; the same error counters with and without the tap; the
  measured resolution recorded.
- **Bench:** harness A. **User:** the tap wires.
- **Coverage:** adds only.
- **Notes:** from `hil_automation` E: a fixture message is a payload struct in wire order, its
  bytes in `test_codec.cpp` and one `answer<Request>()` line in `main.cpp`
  ([Adding a message](../../fixture/README.md#adding-a-message)).

## T17 — Injected replies and captured timing

- **Scope:** a malformed reply before a healthy one, a cut in mid-reply, and a dropped zero-duty
  frame at reversal. The captured timing of `hello`, `watchdog`, `link-loss`, `reset` and the held lines
  gives the waveform verdict that was "not measured" until now.
- **Depends on:** T16.
- **Gate:** the pass criteria of `aux-fixture-timing`, `f411-aux-timing`,
  `h723-aux-fault-injection` and the digital part of `aux-scope-waveforms`.
- **Bench:** harness A, and C for the S3 main. **User:** rewire for C.
- **Coverage:** closes those checks; what needs an analog scope stays open.

## T18 — Powered aux acceptance

- **Scope:** the powered closed loop and the servo on the S3 and F411 aux, as attended cases, by the
  pass criteria of `aux-powered-closed-loop` and `aux-powered-servo`.
- **Depends on:** T12.
- **Gate:** both checks pass and are logged.
- **Bench:** motor with encoder, servo, supply, hardware cutoff. **User:** present throughout (D-9).
  ST-Link writes are refused while the supply is declared (D-3).
- **Coverage:** adds only.

## T19 — Debugging the STM32 boards from VS Code

- **Scope:** OpenOCD configurations, launch entries and `jtag.py`-style commands for the H723 and the
  F411 (D-25), with the watchdog behavior measured in T3. Not related to any test.
- **Depends on:** T3.
- **Gate:** break, step and detach on both boards; the firmware runs on afterwards, and the
  reset cause is as documented.
- **Bench:** both probes, both boards. No user, once wired.
- **Coverage:** none affected.

## T20 — Panel: Python and vdev tests

- **Scope:** the extension shows the Python tests (unittest and pytest) and the HIL cases on
  vdev, case by case (D-42).
- **Depends on:** T7.
- **Gate:** the panel's list equals what the `tools`, `hil-unit` and `host-hil-vdev-*` checks run.
- **Bench:** none. **Coverage:** CI commands don't change.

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
| HWT-05 | T9, T11, T12 |
| HWT-06 | T9, T12 |
| HWT-07 | T1 |
| HWT-08 | T10 |
| HWT-09 | T8, T14. The 35 s windows stay: no evidence that shorter is enough (D-34) |
| HWT-10 | Not done: process starts cost about 5 %, and both guards have a purpose (D-34) |
| HWT-11, HWT-12, HWT-29 | T8 |
| HWT-13 | T6, T9, T13 |
| HWT-14, HWT-15 | T3, T19 |
| HWT-16 | T3 (flash), T11 (reset) |
| HWT-17 | T15 to T17. Power cuts stay by hand (D-45) |
| HWT-18, HWT-19 | T6 |
| HWT-20 | Not done: a release needs no hardware evidence (D-4) |
| HWT-21 | T7 |
| HWT-22 | T1, T9 |
| HWT-23 | Not done: no second fixture (D-45). T14 tries parallel mains |
| HWT-24 | T5 |
| HWT-25 | T6 (list, last passed), T9 (one report format), T10 (pruning) |
| HWT-26 | T1, T3, T6: each updates its documents |
| HWT-27 | T13 for two GUI functions; the rest is listed only (D-47) |
| HWT-28 | T1 (#437), T2 |

## Open hardware checks

Those that name a phase here carry it in their front matter
(`python tools/hwchecks.py list --phase hw_tests:T12`). The others wait for equipment that
this initiative doesn't bring: motor and GUI motor checks, sensors, scope, Pi, robot, other
boards; `uart-pin-change` stays with `hil_automation` D, and the `q*` checks with Q8.
