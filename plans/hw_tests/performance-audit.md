# Performance audit

Where hardware testing time goes, from retained evidence. All times are
**measured** unless a line says *estimate*. No optimization is selected here.

## Sources and limits

| Source | Size | Limit |
|---|---|---|
| Runner reports in `C:/hil/state` | 149 runs, 2026-12-08 to 2026-12-27 | One PC; runs by other checkouts with another state folder are absent |
| `cli.jsonl` transcripts of those runs | Every CLI process with its time | – |
| `aux_hil_bench` reports | 119 | No start or end time |
| GitHub Actions, public and private repositories | All scheduled bench runs, 120 public CI runs | Logs expire |
| PR commits and descriptions | About 10 PRs with a bench part | Commit times, not presence at the bench |
| Agent session records on this PC | 25 sessions | Other tools' sessions are absent; waits can't be tied to bench prompts reliably |

## Typical time per suite

Median over full runs (no `--only`), in minutes.

| Board, suite | Runs | Total (min–max) | Build | Flash | Test calls | Guard | Restore |
|---|---|---|---|---|---|---|---|
| S3 `bare` | 13 | 13.2 (2.2–14.4) | 0.6 | 0.2 | 11.3 | 0.9 | <0.1 |
| S3 `bare-bench` | 17 | 17.4 (2.0–19.6) | 1.7 | 0.4 | 13.5 | 1.1 | 0.2 |
| S3 `bare-bench --generic` | 2 | 32.7 (31.8–33.6) | 4.1 | 0.7 | 25.5 | 2.1 | 0.2 |
| S3 `fixture` | 5 | 3.5 (2.9–5.3) | 0.6 | 0.2 | 1.6 | 0.5 | 0.2 |
| S3 `nightly` with host build | 5 | 27.3 (22.7–37.3) | 2.3 + 11.3 host | 0.6 | 13.4 | 1.1 | 0.3 |
| H723 `bare` | 25 | 8.9 (4.2–9.8) | 0.2 | 0.4 | 7.4 | 0.5 | 0.1 |
| H723 `fixture` | 5 | 4.7 (3.3–5.0) | 0.2 | 0.5 | 2.5 | 0.7 | 0.1 |
| H723 `recovery` | 6 | About 19 for a complete run (17.3–22.7) | 0.4 | <0.1 | 11.3 median | 1.0 | 0.1 |
| H723 `nightly-recovery` | 1 | 27.1 | 1.3 | 0.6 | 23.1 | 1.9 | 0.1 |

The `recovery` phase medians mix in stopped runs; the total is for complete ones only.

## Where the time went, all 149 runs

24.2 hours in total.

| Phase | Hours | Share |
|---|---|---|
| Test calls | 15.4 | 64 % |
| Host build and validation (`--build-host`) | 4.1 | 17 % |
| Firmware build | 2.1 | 9 % |
| Per-case guard | 1.5 | 6 % |
| Flash or OTA | 0.6 | 2 % |
| Restore | 0.3 | 1 % |
| Preflight | 0.1 | <1 % |

- By board: S3 17.2 h in 90 runs, H723 7.0 h in 59.
- By result: passed 17.2 h, infrastructure error 2.4, failed 1.7, deferred 1.5,
  passed after a rerun 1.4. So **5.6 h, 23 %, went to runs that gave no pass**;
  the 1.5 h of deferred runs is almost all host build for a board that wasn't
  there.

**Flashing is not a bottleneck** (2 %). **Test bodies are**, and within them
fixed waits.

## Slowest cases

| Case | Median call s | Runs on | What the time is |
|---|---|---|---|
| S3-21 `test_time_sync` | 180.5 | S3, twice with `generic` | Fixed 180 s |
| H7-02 idle, traffic | 181.4, 185.2 | H723 | Fixed 180 s each |
| H7-R2 early, late, middle | 109.5, 62.8, 56.4 | H723 recovery | Real installs |
| H7-R7 capacity | 97.9 | H723 recovery | A real near-capacity install |
| H7-R6 hang, fault | 84.3, 73.1 | H723 recovery | Three watchdog starts, DFU restore |
| S3-05 sources | 78.7 | S3, twice with `generic` | Two fixed 35 s windows |
| H7-F9 cross clock | 71.9 | H723 fixture | A fixed 60.5 s wait (`test_h723_fixture.py:920`). The S3 twin (8.8 s) counts the time since the fixture session opened, so in a full suite it hardly waits |
| S3-22 OTA | 63 | S3, by hand | Upload and reboot |
| H7-R5, S3-16, H7-04 | 57, 54, 56 | – | Many CLI calls and reboots |
| S3-19, S3-27 | 52, 52 | S3 | 35 s fixed stack observation each |

### Fixed waits

| Suite | Fixed wait | Test calls | Share |
|---|---|---|---|
| S3 `bare-bench` | 180 + 70 + 35 + 35 = 320 s | 810 s | 40 % |
| S3 `bare` | 180 + 70 + 35 = 285 s | 680 s | 42 % |
| H723 `bare` | 360 s | 444 s | 81 % |
| H723 `fixture` | 60.5 s | 150 s | 40 % |

These are observation windows with a purpose (drift, stack marks, link timing).
Whether each window must be that long is the question (HWT-09).

## Recurring overhead

| Operation | Cost | Count | Notes |
|---|---|---|---|
| CLI process per command | Each opens the port, sends GET_INFO, runs one command | About 2,640 per S3 `bare-bench`, 580 S3 `fixture`, 490 H723 `bare`, 1,450 `nightly-recovery` | Includes about 420 `set` and 175 `info`. The share of the calls spent on process start is not separated |
| Per-case guard | Median 2.4 s (S3), 4.7 s (H723) per case | 27, 7 to 27 | About 7 CLI calls before and after. The end check of one case and the start check of the next see the same state |
| SAVE and reboot | A few seconds each | About 66 per S3 `bare-bench` | Persistence cases need them |
| S3 image switch | 14 s | 2–4 per run | Plus a restore |
| H723 flash | 26–37 s by OTA; 2 s if unchanged | 1–2 | – |
| F411 update through the main | 6.2 s SPI, 41 s I2C | Per case | – |
| F411 DFU flash | Not measured; needs a person at BOOT0 and NRST | Several per aux session | [ST-Link](stlink-assessment.md) |
| Fixture flash | 14 s | Rare | – |

## Failures and reruns

| Measure | Value |
|---|---|
| Runner runs | 149 |
| Clean pass | 91 (61 %) |
| Passed after a rerun | 8 |
| Failed | 14 |
| Infrastructure error | 27 |
| Deferred or pending as a whole | 9 |
| Case reruns | 44, 20 min in total |

- **Automatic reruns are cheap.** A whole new run costs 9 to 33 min.
- **Infrastructure errors outnumber test failures 2 to 1.** Causes: port absent,
  CLI `info` timeout, unrecovered earlier run, stale build configuration.
- **Most test failures came from bring-up** of the fixture suites (S3 on
  2026-12-14, H723 on 2026-12-16) and of recovery (2026-12-20), not regressions.
- **Repeat offenders:** `test_h723_stack` 6 (3 in the first boot after an OTA
  confirmation, [#419](https://github.com/drivelinkorg/drivelink_v2/issues/419)),
  `test_conformance_pinless` on the H723 5 (real defects, fixed),
  `test_motor_mock_stall` 5 (host timing, fixed in
  [396](https://github.com/drivelinkorg/drivelink_v2/pull/396)),
  `test_servo_real_no_servo` 2
  ([#493](https://github.com/drivelinkorg/drivelink_v2/issues/493)).
- **Aux script:** 18 of 119 failed and 41 stayed pending; there is no rerun and
  no elapsed time.

## Selection

`hil.py affected` decides what a PR runs. Checked offline with `select_affected`:

| Changed file | S3 | H723 | Problem |
|---|---|---|---|
| `firmware/test/uart_comm/smoke_h723_cdc.py` | `nightly` | `bare` | An H723-only script selects the longest S3 suite |
| `firmware/targets/stm32h723/…`, `firmware/platforms/stm32/…` | `bare` | `bare` or more | The `firmware/` catch-all (`tools/hil.py`, last rule) includes H723-only code: 13 min for nothing |
| `host/test/h723_uart_bench.py`, `pin_drive_bench.py`, `ros_command_check.py`, `install_smoke.py` | `bare` | none | `host/test/*.py` catch-all; the S3 suite uses none of them, and the H723 isn't selected |
| `aux_controller/…` | `bare[test_aux …]` | none | The selected cases don't run aux firmware (HWT-08) |
| `host/test/hil/test_h723_fixture.py` | `bare-bench` | `nightly` | S3 suite not affected |
| `host/test/hil/test_imu.py` | full `bare-bench` | none | One case file selects everything |
| `protocol/test/…` | `bare-bench` | `bare` | A native test file |
| `hwcaps/` board file of another MCU | none | `bare` | The H723 rule takes all of `hwcaps/` |
| Any H723 match | – | always the whole suite | No case filter |

Selection also has a blind side: GUI, agent and bench-script changes select
nothing that runs them, and only a note says that aux cases are missing.
11 of the 149 retained runs used `--affected`; most were chosen by hand.

## Differences between controllers

- The H723 suite is shorter because it covers less, not because it is faster:
  without the time cases its `bare` calls take under 90 s.
- The guard costs twice as much per case on the H723. The CDC port is resolved
  again for each device object (**inferred** cause).
- S3 build time is higher because each image is a full IDF build tree.

## Local against CI

- Public CI (software only): median 10 min for a PR run (66 successful runs,
  maximum 37). It covers builds of every hardware image, native and vdev tests.
- Hardware runs have no CI equivalent for PRs. Private workflow: successful bench
  jobs 23–38 min, of which 6–17 min is the host build; failed nights 10–22 min.
- GitHub started the scheduled job 3 to 17 hours after its set time, and one bench
  job then waited 2 h 10 min for the runner PC.

## Waiting for people

This is the largest delay to a PR, larger than all run times.

| PR | Software part done → bench recorded |
|---|---|
| [330](https://github.com/drivelinkorg/drivelink_v2/pull/330) | 2.3 h |
| [331](https://github.com/drivelinkorg/drivelink_v2/pull/331) | 5.7 h |
| [290](https://github.com/drivelinkorg/drivelink_v2/pull/290) | 6.7 h |
| [495](https://github.com/drivelinkorg/drivelink_v2/pull/495) | 7 h |
| [477](https://github.com/drivelinkorg/drivelink_v2/pull/477), [474](https://github.com/drivelinkorg/drivelink_v2/pull/474), [473](https://github.com/drivelinkorg/drivelink_v2/pull/473) | About 13 h each, overnight |
| [482](https://github.com/drivelinkorg/drivelink_v2/pull/482) | 18 h |
| [338](https://github.com/drivelinkorg/drivelink_v2/pull/338) | 27 h |
| [355](https://github.com/drivelinkorg/drivelink_v2/pull/355) | 40 h |

- The matching hardware runs take 10 to 60 min (*estimate* from the suites named
  in each PR). The rest is nights, availability, wiring, prompts and approvals,
  which the evidence can't separate.
- In the local agent sessions a question waited 1 to 24 min for its answer when
  the user was present (examples: 14.8 min for a pin confirmation, 7.3 min for a
  flash). Limited sample.
- Bench work is serial: one operator, one fixture, one aux harness.

## Bottlenecks and root causes

| Rank | Bottleneck | Root cause | Finding |
|---|---|---|---|
| 1 | Hours from "ready for bench" to "bench done" | Per-step approval, manual wiring, flashing and buttons; one operator | HWT-22, 05, 16 |
| 2 | Fixed observation windows | Durations chosen with margin, repeated per image and mode | HWT-09 |
| 3 | Host build in scheduled runs | `--build-host` runs all of `host-win` before the board is checked | HWT-19 |
| 4 | Second full pass on `generic` | Suite definition, tied to the release check | HWT-11 |
| 5 | Broad or misdirected selection | Catch-all rules, no H723 filters | HWT-08 |
| 6 | Runs lost to infrastructure | Absent board found late; recovery needed | HWT-18, 19 |
| 7 | Many short CLI processes and double guards | One process per command; guard at both ends of a case | HWT-10 |

## Optimization opportunities

*Estimates*, from the medians above, not additive. None is selected.

| Opportunity | Possible saving | Main risk |
|---|---|---|
| Check port and board before any build | 6–17 min per failed night; helps manual runs too | None known |
| Reuse a CI or incremental host build | 6–17 min per scheduled-type run | Tested binary must match the commit |
| Shorter or merged clock runs | H723 `bare` 3 min of 9; S3 2–3 min per image | Weaker drift evidence |
| One stack window during another long case | 0.6–1.2 min | A stack mark must cover the intended load |
| Smaller `generic` set | Up to 9–14 min per nightly | Image-specific faults missed |
| Board-aware selection with H723 filters | 13–17 min for H723-only changes | A wrong rule skips coverage |
| Drop the duplicate placement case on the bench | 17–34 s | None known |
| H7-F9 counts session time as S3-F8 does | Up to 60 s of a 4.7 min suite | None known |
| One guard between cases | About 0.5 min per S3 run | Blame for a dirty state is less clear |
| A long-lived CLI or library session for the cases | Unknown; measure first | Hides reconnect faults the processes now exercise |
| Run S3 and H723 at the same time | The shorter of the two runs | One fixture; USB load on time cases |

## Missing measurements and how to get them

| Unknown | Measurement |
|---|---|
| Time of wired aux cases, and the human share | Add start, end and prompt-wait times to the aux report |
| Process start against command time | From `cli.jsonl`: compare `info` with a persistent client on vdev first, then one approved run |
| SWD against DFU against OTA flash time, and probe error rate | 20 timed cycles for each board at several clock speeds |
| Which generic cases can differ | Compare metrics by image in the retained reports; then a list by reasoning |
| Shortest safe clock window | Replay recorded ping samples with shorter windows, offline |
| Human wait, split into approval, wiring and buttons | Log prompt time and answer time in the bench tools for two weeks |
| Whether H7-F9 can count the session time as S3-F8 does | Read the reason in the M10b plan |
| Time from ready to bench done, by cause | A line in the PR template or a small field in the hardware log |
