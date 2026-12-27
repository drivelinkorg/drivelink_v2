# Redundancy audit

Each overlap has exactly one class from the request. Nothing here is a decision
to remove a test. Case IDs are from the [inventory](test-inventory.md); times are
medians from retained runs.

## Summary

| ID | Overlap | Class | Repeated cost |
|---|---|---|---|
| R-01 | S3-18 inside S3-19 on the bench | **Unnecessary duplication** | 17 s per run, 34 s with `generic` |
| R-02 | H7-04 (runner) and `h723_conformance.py` | **Unnecessary duplication** (entry point) | Maintenance only |
| R-03 | S3 and H723 fixture modules | **Potentially consolidatable coverage** | About 700 near-parallel lines |
| R-04 | Normal cases repeated on `generic` | **Intentional regression or safety coverage** | 9 to 14 min per run |
| R-05 | Time sync at 180 s, up to 2× per board | **Potentially consolidatable coverage** | 3 to 6 min per run |
| R-06 | UART HIL app against native and vdev framing tests | **Requires further investigation** | Build, 2 flashes, its own suite step |
| R-07 | 10 case bodies on vdev and on the bench | **Legitimate integration-level verification**, with exceptions below | About 6 min of S3 `bare` |
| R-08 | Raw smokes and CLI smokes of the core (S3-01, S3-03) | **Potentially consolidatable coverage** | <9 s |
| R-09 | Motor mock on the bench (S3-09) and real modules with no motor (S3-10) | **Requires further investigation** | 30 s |
| R-10 | Fixture disarm and watchdog against the safety smokes | **Necessary independent verification** | 8 s each |
| R-11 | Bare pin cases and fixture cases on the H723 | **Legitimate integration-level verification** | 29 s |
| R-12 | H723 bare cases again inside `recovery` | **Intentional regression or safety coverage** | 8 min per recovery run |
| R-13 | Aux cases per aux MCU and bus | **Legitimate platform-specific verification** | Per wired run |
| R-14 | Aux protocol checks also in native and vdev | **Legitimate integration-level verification** | – |
| R-15 | `aux_hil_bench` and `pin_drive_bench aux-drive` setup | **Potentially consolidatable coverage** | Maintenance |
| R-16 | Stack observation on normal and bench image | **Legitimate platform-specific verification** | 52 s each |
| R-17 | Automatic rerun of failed cases | **Intentional regression or safety coverage** | One case each |
| R-18 | GUI bench tests against CLI cases | **Legitimate integration-level verification** | By hand |
| R-19 | Per-case guard (identity, slot, layout) | **Intentional regression or safety coverage** | 61–79 s per `bare-bench` |
| R-20 | S3 and H723 fixture self-qualification | **Potentially consolidatable coverage** | <9 s |

## Details of the significant ones

### R-01 Loop placement runs twice on the S3

- **Tests:** `test_loop_affinity` and `test_loop_affinity_link`
  (`host/test/hil/test_loop_affinity.py:15, 34`). Both call
  `loop_affinity_smoke.run` on the normal image; the second adds
  `check_stacks=True` and 35 s of observation.
- **Unique coverage of the first on the bench:** none (**verified** by reading).
  It is needed on vdev, where the second does not run.
- **Possible change:** limit the first to vdev. **Risk:** the checklist ID
  `HIL-AFFINITY` must move with it.

### R-02 Two doors to H723 conformance

- `h723_conformance.py` calls the same `_conformance` body as H7-04 and predates
  H723 support in the runner (**inferred** from the phase order). It is still
  documented in `docs/bench.md` and in the HIL README.
- **Risk of removal:** some procedures cite the command.

### R-03 Two fixture modules

- **Tests:** `test_fixture.py` (743 lines) and `test_h723_fixture.py` (936).
- **Measured similarity** (line-based ratio by function): `_wait_quad_done`,
  `_poll_bulk_for`, `_us_to_capture_tick` and `read_count` are identical;
  `_h723_status` 0.85, ordered clock helper 0.83, servo 0.82, `_capture_*` 0.75,
  disarm 0.70, pwm 0.68, reversal 0.64, self-qualification 0.63, watchdog 0.62,
  cross clock 0.53, encoder 0.26. Only `shared_timer` has no S3 counterpart.
- **Real differences:** client open (UART or CDC), channel map, encoder ceiling
  and filter limits, timing tolerances.
- **Why:** M10b wrote the H723 cases beside the qualified S3 suite rather than
  changing it.
- **Risk:** the S3 suite is qualified evidence. A shared body needs a
  re-qualification run on both boards.

### R-04 Everything again on the generic image

- **Tests:** in `nightly` (and `--generic`) each normal S3 case runs again on
  `generic` (`run_images`, `tools/hil.py:351`).
- **What differs between the images:** flash and PSRAM modes and the memory
  layout. Cases whose result depends on that: stacks, boot, OTA, timing under
  load. Cases that hardly can: protocol answers, identity, enum discovery.
- **Evidence:** no retained run shows a case failing on `generic` only. The one
  generic problem was a stale build configuration, caught before flashing.
- **Class:** intentional; the release check requires it. The *depth* is the open
  question: a small set that depends on the image may be enough.
- **Risk:** a generic-only fault in a case left out would reach a release.

### R-05 Clock model runs

- **Tests:** S3-21 (180 s, and again on `generic`), H7-02 idle and traffic
  (180 s each), S3-F8 and H7-F8 against the fixture clock, vdev and the time
  smoke in `host-integration`.
- **Unique coverage:** drift and jitter of a real crystal and link; traffic adds
  load. The fixture cases measure the same clock against an independent
  reference in 9 s (S3) and 72 s (H723).
- **Why 180 s:** the contract needs selected pings that span 30 s
  (`docs/protocol/time.md:89`); a 22 s run failed twice, and the duration was
  raised to 180 s with a wide margin (**verified** in the log and PR records).
- **Options:** one run that switches from idle to traffic; a duration tied to
  the contract; the long run only on release. **Risk:** slow drift needs time.

### R-06 The UART HIL app

- **Tests:** 22 cases against a separate test image. 352 retained passes, 0
  failures.
- **Overlaps:** native `test_core_link` and `test_firmware_link` (framing, CRC,
  resync), `host-link`, and every normal case, which uses the same transport.
- **Possibly unique:** behavior of the real UART driver and FIFO under bursts of
  maximum frames, and the component as a stand-alone.
- **Cost:** 1–2 s of tests, but a build, a flash, a restore and a third image in
  the runner, about 75–95 s when run alone.
- **To decide:** which of the 22 can fail on hardware while native and normal
  cases pass. Not settled by reading alone.

### R-07 The same bodies on vdev and on the bench

vdev runs the real core and mock modules over TCP. The bench adds the scheduler,
flash storage, the serial link and the real clock.

| Case | What hardware adds | Unique value |
|---|---|---|
| S3-16, H7-04 conformance | Persistence in real storage, target registration, real refusals | High. Found H723 storage and slot faults ([#319](https://github.com/drivelinkorg/drivelink_v2/issues/319), [#322](https://github.com/drivelinkorg/drivelink_v2/issues/322)) |
| S3-26 stall monitor | Real task starvation | High. Found the core-pinning fault ([#397](https://github.com/drivelinkorg/drivelink_v2/issues/397)) |
| S3-21 time | Real clocks | High |
| S3-18 loop affinity | Real core placement | High, once |
| S3-20 link trial | Real rate change | High |
| S3-01 hardware smoke | Storage and reboot | Medium |
| S3-09 motor mock | Link timing of commands | Medium, see R-09 |
| S3-07 capture, S3-08 test generator | Buffers and rate on the target | Medium |
| S3-06 identity | Storage of one string | Low; S3-16 covers storage |

### R-09 Motor mock on the bench

S3-09 runs the cascade on mocks that vdev also runs. S3-10 runs real modules on
the same loops. What S3-09 adds over both is command timing on a real link with a
moving mock plant. It has failed in its setup on fresh boots
([#420](https://github.com/drivelinkorg/drivelink_v2/issues/420)) with no known
cause, so it may still be finding something. Keep until that is explained.

### R-10 Defense in depth that must stay

The disarm and watchdog paths are tested four ways: native logic, vdev, the
smoke on a real board (state only) and the fixture (the pin itself). Only the
fixture proves that the output stops; only the native tests reach every state.
None replaces another. The same holds for the H723 loader: native record tests,
LED holds, and interrupted installs.

## Does each hardware group add value over software-only tests?

| Group | Verdict | Basis |
|---|---|---|
| A1 bare S3 | Yes for storage, timing, drivers and pins; low for S3-02, S3-06 and most of S3-28 | Table above |
| A2 bench image | Yes: resets, watchdog, crash record can't run on vdev | Case bodies |
| B, C fixture | Yes: the only measurement of outputs | Independent instrument |
| C recovery | Yes: the only end-to-end proof of the loader | Log rows M9c |
| D wired aux | Yes, the highest defect yield | [Aux parity](aux-controller-parity.md#defects-these-runs-found) |
| E `h723_uart_bench` | Yes: the only UART link run on the H723 | – |
| F GUI bench | Some: the GUI's backend is `libdrivelink`, tested elsewhere; OTA and link trial dialogs gain most | **Inferred** |

## Cases that never failed

In 149 runs, 29 current S3 cases and 4 H723 cases never failed on hardware, among them
`test_conformance_gpio` (45 passes), `test_time_sync` (43) and
`test_smoke_sources_firmware` (44). This says little alone: these runs mostly
tested changes that software checks had already passed. It does support asking
whether each needs to run on *every* change or only on related ones and before a
release.

## Redundant execution across runs

- **Whole suites rerun after small fixes.** Bench parts of PRs often run a full
  suite again after a review fix, because a new firmware digest invalidates the
  earlier evidence. Correct by rule; there is no notion of "same firmware content
  for this area".
- **Nightly over PR runs.** A nightly repeats on `main` what the last PR ran on
  its head. It would catch merge effects. No retained nightly found one.
- **Over-broad selection** causes more repeats than any single duplicate test
  ([performance](performance-audit.md#selection)).
