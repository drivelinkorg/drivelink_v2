# T5 — Safety on the H723, OTA on the S3

[Roadmap](roadmap.md#t5--safety-on-the-h723-ota-on-the-s3) · Design [§3](design.md#3-board-adapters),
[§13](design.md#13-coverage-ledger) · Decisions D-65 to D-69. Findings HWT-04, HWT-24.

**Branch.** Stacked on T4 (`hw_tests-phase-t4`) at the user's request, while T4 waits for its bench
runs. This is an exception to "never stack on an open branch". The PR goes into
`hw_tests-phase-t4`. T5 needs T4's code, not its bench results. Fixes from T4's bench runs come in
by merging that branch, never by a rebase. Once T4 has merged, the PR's base changes to `main`.

**Two parts.** Part 1 is the code, in a cloud session without a board. Part 2 is the bench, with
`/bench-run` on the bench PC, after T4's Part 2.

## Part 1: steps

1. **Raw smokes follow the board.** `Client` in `smoke_core_firmware.py` opens the port again after
   a reboot when the adapter says that the port goes away (`keeps_port`). It finds the port by UID and
   opens it without DTR, as `smoke_h723_cdc.py` does; both use one function.
   - The adapter says what a crash record holds, and passes it to the smokes as arguments:

     | Record | S3 | H723 |
     |---|---|---|
     | Panic (`BenchCrash`) | PC, no cause, no address | PC, cause with UNDEFINSTR (`0x10000`), no address |
     | Watchdog | PC, no cause | No PC, a task name, reset reason 6 |

   - On the H723, a stall of the control loop also starves `main`, which beats for the link, USB and
     timer participants. The record then names one of those, so the smoke asks only for a name. Step 3
     checks the attribution.
   - Before each `BenchCrash`, the smoke waits until the app has run for 3 s: three crashes before
     the startup is marked healthy (at most 2 s) would end in the loader's hold, not in safe mode.
     The third crash must still come within 30 s of its boot, or the crash count clears.
   - Tests: `test_raw_smokes_unit.py` with a fake port that disappears at a reboot, comes back
     under another name, and gives a stale handle; records of both boards, and each wrong one refused.
2. **The H723's `bench` image** (D-65): the `crash` build, in `images` and `stack_images` of its
   adapter.
   - The writers check a digest for each image. Today `H723Flash` and `H723OtaFlash` know only that
     of `normal.bin`. The recovery record keeps only the normal image, which is all a restore writes.
   - The gaps `HIL-SAFETY`, `HIL-SAFETY-BENCH`, `HIL-SAFE-MODE` and `HIL-WATCHDOG` go from
     `[gaps.h723]`.
   - A stack case on the `bench` image, `HIL-H723-STACK-BENCH`, with the body of `HIL-H723-STACK`.
     Its baseline row stays `{}` until B2 measures it. The S3 has `HIL-STACK-BENCH` for it, so it
     gets a gap (T8).
   - Tests: `test_boards.py`, `test_runner.py`: both images are built, flashed and restored; a file
     that differs from its digest is refused; the slot follows each OTA install.
3. **Loop attribution**, `HIL-LOOP-ATTRIBUTION`, on the `bench` image, over the CLI. It adds a
   priority-1 loop without pins, saves, reboots, and stalls that loop for 10 s on the disarmed board.
   - Pass: one watchdog reset; `crash-record` names `core_loop_<id>`; the uptime then grows without a
     break for two watchdog windows (10 s) and fits a single reset; the layout is restored.
   - A shared case. The S3 gets a gap (T8), because its record was never checked for this.
   - Tests: the body against a fake device: right name, `h723_main`, no reset, a second reset.
4. **Startup images as recovery cases**, in `test_h723_recovery.py` and `bench/h723_recovery.py`.
   Each is written over ROM DFU, which keeps the slot: an OTA trial would roll back at the first
   watchdog reset. Each ends with A written over ROM DFU.

   | Case | Checklist ID | Pass |
   |---|---|---|
   | `startup_watchdog[starve]` | `HIL-H723-STARTUP-WATCHDOG` | `crash-record`: watchdog, `link_rx`, reset reason 6 and the image's ELF. LED: 8 blinks. No second reset in 10 s |
   | `startup_watchdog[tim5-stall]` | same | The same with `tim5_clock` |
   | `startup_selftest` | `HIL-H723-SELFTEST` | LED groups 11, 1 and the boot counter's digits. After an NRST the counter is one higher. 12 and 13 fail with their stage and digits in the message |
   | `startup_hold[late-start]` | `HIL-H723-STARTUP-HOLD` | The loader holds on 8 blinks after three watchdog starts of about 9 s each |

   - `h723_led.py` gets a decoder for digit groups. `decode()` drops the last group of a report and
     merges equal neighbours, so it can't read them.
   - `late-start` gets its own wait and its own minimum time to the hold. The app answers for a few
     seconds in each start, so an answer isn't a failure of the case.
   - `restore_a` learns the case "another image runs in A's slot": it writes A over ROM DFU. Today it
     would use OTA, which flips the slot.
   - The four images join `recovery_images`; the test file takes its list from the adapter.
   - Tests: `test_h723_led.py`; `tools/tests/hil/test_h723_recovery.py` with a fake board for each
     image, with the normal image in its place (each case must fail), and with a wrong name, a second
     reset and a counter that doesn't move; `restore_a` from each image.
5. **S3 OTA pair** (D-67). The runner builds the second image with the existing `ota-image` mode of
   `bench_fw.py` when the OTA case is selected, and passes both files to pytest as it does with
   `--h723-images`. `hil.py run` loses `--ota-baseline` and `--ota-candidate`, and the adapter loses
   `explicit_ota_images`. The checks of the pair stay. `ota_smoke.py` keeps its own options.
   - **Back to A:** the campaign ends in the slot where it started. After a failure the case itself
     brings the board back: an open upload is aborted, B pending is rolled back by a reboot, B
     confirmed gets A over OTA, A pending is confirmed.
   - `restore_board` does the same when the run was cut off, for `hil.py recover` too. Today it
     refuses with "OTA state or active slot changed". The recovery record names the second image; any
     other image or slot is still refused.
   - Tests: `test_runner.py`: the pair is built only when needed and never for `generic`; a run cut
     off in each of these states restores; an unknown image is refused; a record without a second
     image behaves as before.
6. **Selection, ledger and docs.**
   - D-68: in `hil.py`, core, safety, watchdog and safety smoke paths pick `bare-bench` on the H723,
     and the startup images' paths pick `recovery`. `recovery` and `nightly-recovery` include the
     `bench` cases, and `recovery` ranks above `bare-bench`. The smokes and `test_core.py` join the
     H723's paths. Tests: `test_runner.py`.
   - `python tools/hil.py ledger --write`.
   - `docs/bench.md` (startup images, runner suites, crash checks, OTA pair), `docs/development.md`
     (suites), the READMEs of `host/test/hil`, `host/test/bench` and the H723 target. The by-hand
     steps stay for a board without the runner, but point to the cases.

No firmware changes. If a case shows that the firmware is wrong, stop and ask.

## Gate

The affected CI jobs; no `ci:full`. Label the draft `ci:affected` when Part 1 is done.

## Part 2: bench

Ask the user before each run: both boards are wired. No motor or driver supply.

- **B0.** The user confirms the H723's NRST and LED lines. T4's Part 2 has passed and its branch is
  merged into this one. Note the time of `bare-bench` and `recovery` before T5.
- **B1. S3 `bare-bench`,** twice. The OTA case passes and the board ends on its slot.
- **B2. H723 `bare-bench`,** twice. Put the measured marks in the `bench` row of
  `stack_baseline_h723.json`.
- **B3. H723 `recovery`,** twice. Check the limits for `late-start` against the measured times.
- **B4. Without the injection.** Each new case fails once, with a scratch edit that is never
  committed: the smokes and step 3 without their `BenchStall` and `BenchCrash` requests, the startup
  cases with the `variant` image, the OTA case with the baseline as its candidate. The safety smoke on
  the `normal` image has no fault request: leave out its command frames. The board is restored after
  each.
- **B5. Cut-off OTA run.** Stop the runner during the S3's OTA case once, then `hil.py recover`.
- **B6. Close:** delete `h723-loop-starvation`, take the line of `late-start` and `tim5-stall` out of
  `h723-loader-hardware`, log the runs, and record the groups' times before and after.

## Exit criteria

- Each new case passes twice in a row on its board and fails once without its injection.
- After every case, also a failed one, the board is on its image, slot and layout.
- `hil.py ledger` shows no H723 gap marked T5, and no ID or target is lost.
- An S3 run that was cut off during the OTA case restores with `hil.py recover`.
