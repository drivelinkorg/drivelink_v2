# T8 — Shared cases on both mains, and depth

[Roadmap](roadmap.md#t8--shared-cases-on-both-mains-and-depth) · Design [§3](design.md#3-board-adapters),
[§4](design.md#4-names), [§13](design.md#13-coverage-ledger) · Decisions D-22, D-32 to D-34, D-53,
D-80 to D-85. Findings HWT-01, HWT-09, HWT-11, HWT-12, HWT-29.

**Two parts.** Part 1 is the code, in a cloud session without a board, an ESP-IDF build or the user's
inventory. Part 2 is the bench, with `/bench-run` on the bench PC.

**No firmware, wire or fixture change.** If a case shows that the firmware is wrong, stop and ask. No limit
is loosened to make a case pass: a limit that differs between the boards is adapter data with its reason.

**Beside other phases.** T3, T7, T9a and T10a run at the same time and may merge in any order. Merge `origin/main`
before Part 1 ends and again before the PR is ready. Of two PRs that meet, the one that merges second adapts.

- **T3** ([its PR](https://github.com/drivelinkorg/drivelink_v2/pull/520)) changes `tools/hil.py`, `tools/bench_fw.py` and
  `host/test/bench/cli.py`: keep changes there small.
- **T3 and T9a** also change the restore and `recover` in `tools/hil.py`: T3 adds the ST-Link rescue as the last step, T9a asks
  before the fixture's reset pulse. Step 5 changes the same functions. After taking in either, run the interrupted-run tests of all
  of them together. A cut-off OTA must come back over USB alone: without a confirmation, a pulse or a rescue.
- **T9a** changes the layout of the bench file. If it is on `main`:
  - The roles of step 4 go to `[boards.<name>.harness.roles]` on both mains, and `aux_roles` stand in `[harness.a.h723]`.
  - The pins of a wired harness are no longer unconnected. GPIO conformance picks from the pins that the loader leaves, not
    from the list in the file.
  - `aux_bus_bench.py` refuses pins of a wired harness. The new form of `run` keeps that refusal.
  - `--confirm-pins` is gone. B6 needs a stored confirmation (`hil.py confirm`) in its place.
- **T7** reads `full_only`, a boolean on each case of `list --json`, to leave these cases out of a group in the panel. Keep
  that name. If T7 is on `main` before this PR merges, this PR adds the profile "Run long" to the extension, which starts the
  same selection with `--long`, and records `list.json` again. Otherwise T7's PR adds it.
- **SIM3** of `simulation` changes `imu_smoke.py`, `integration.py` and `bench/vdev.py`. Step 1 changes the first of them too.
- **Recordings** (`events.jsonl`, `list.json`): in a merge conflict record them again, never merge by hand.
- **T10a** rewrites `tools/hilrun/changed.py` with a table of code areas, `tools/hilrun/areas.toml`, and leaves the case files, the
  ledger and `selection.by_groups` to this phase. If it merges first, leave out the `--changed` part of step 6 with its
  comparison over 50 PRs, and take D-85 out of this PR. Put the new, merged and renamed checklist IDs into its table instead,
  and let `--changed` take the generic set of D-82 from the marker. If this phase merges first, T10a does that.
- **Decision numbers:** T10a has D-78 and D-79, T9a D-86 to D-90, T7 D-91 to D-93. If D-80 to D-85 are taken on `main` by
  then, renumber those of this PR.

## Part 1: steps

Facts marked *(check)* were read in the code or measured on one board only. Verify them before building on
them.

1. **The smokes take the device.** On the H723 the USB port goes away at a reboot, so a case passes the
   adapter's device (`CdcDevice`), not an endpoint.
   - `hardware_smoke`, `identity_smoke`, `capture_smoke`, `testgen_smoke`, `motor_smoke.run`, `servo_smoke`,
     `imu_smoke`, `loop_affinity_smoke` and `ota_smoke` get `cli=None`, as `time_smoke.run` and
     `motor_smoke.run_real` have it. Their command lines and `host/test/integration.py` stay as they are.
   - `OtaDevice` overrides `reboot` with a longer wait and the probe `ota-status`. The H723 needs both on a
     `CdcDevice`: make them arguments of one function, not a second class.
   - A smoke that reads `endpoint` for "is this a real board" or a raw port uses `cli.endpoint` after the first
     command. Before that it is `None` on a `CdcDevice`. The `async_probe` process gets the endpoint found last.
   - `smoke_protocol_firmware.py` takes its link arguments from `add_link_args`, so it finds the H723 by UID and
     opens it without DTR. Its case uses `run_smoke`. `smoke_sources_firmware.py` already does.
   - Tests: each smoke's body gets a device whose endpoint changes at a reboot. The existing fakes in
     `host/test/bench/tests/fakes.py` and `hil/tests/raw_board.py` are the start.
2. **Limits in the adapters** (`bench/boards.py`), each with its reason in a comment:

   | Limit | S3 | H723 |
   |---|---|---|
   | Capture ring | PSRAM, more than 32 KB required | 64 KB (`memory_map.json`), so 16 refs hold 1000 samples |
   | Test generator capture (8 refs, 3 s at 1 kHz: 96 KB) | every tick | Every second tick; the loop stays at 1 kHz |
   | Fixed tasks with a stack floor | `main`, `link_rx`, `link_tx`, `diag`, `timer`, `core_cfg` | the same, `usb_service`, `watchdog` |
   | Motor stall (D-84) | 2 s, Fault seen during the stall | 500 ms, no proof of the order: one core |
   | From a stall to the boot after one watchdog reset | measured in B3 | 8 s |

   - The sizes follow `info['capture_capacity']` where that is enough, so a third main needs no entry.
   - With a divider, the test generator case compares tick steps with the divider, and the longest tick with
     the loop's period and not with the capture's.
   - Tests: `test_boards.py`; the arithmetic of each capture against both capacities and vdev's.
3. **`core`, `safety` and `clock` on both mains.** The gaps marked T8 of these groups go from `[gaps.h723]`:
   `HIL-CORE-SMOKE`, `HIL-PROTOCOL`, `HIL-CORE-LAYOUT`, `HIL-IDENTITY`, `HIL-CAPTURE-MOCK`, `HIL-TESTGEN-MOCK`,
   `HIL-MOTOR-MOCK`, `HIL-MOTOR-STALL`, `HIL-SOURCES`, `HIL-CLOCK`.
   - **Clock** (D-32): `test_time_sync[idle]` and `[traffic]` on every main, 75 s each. `hil.py run --long`
     passes `--long` to pytest, which makes it 180 s; the report records it. On both boards traffic allows no overrun.
     `test_h723_time` goes. `--long` changes no selection.
   - **Stacks:** one shared body for `HIL-STACK-NORMAL` and `HIL-STACK-BENCH`: two added loops, the marks over
     35 s, floor and baseline. The placement part runs only where the board has two cores. The S3 keeps every
     check that it has today. `test_h723_stack*` go.
     Set both rows of `stack_baseline_h723.json` to `{}`: the body changes the load, so B2 measures them. The old
     numbers stay in the PR.
   - **Placement** (HWT-29): `test_loop_affinity` runs only on vdev.
   - **`HIL-LOOP-ATTRIBUTION` on the S3:** its task watchdog watches real-time loops only, and its panic handler
     stores the name of the current task *(check)*. So the added loop is set to `realtime=true` on both boards, if
     the H723 accepts it with priority 1 *(check in the layout validation)*; otherwise the adapter says so. The S3's
     task watchdog also reports reset reason 6. Only B3 can show that the record names `core_loop_<id>`.
   - Tests: the shared bodies against fakes of both boards; the stall body with and without the frame during the stall;
     `--long` from the command line to `time_smoke`.
4. **Pins and buses on the H723** (D-80).
   - **One role set** for the bare bus cases on both mains: `aux_sclk`, `aux_mosi`, `aux_miso`, `aux_cs0`, `aux_sda`,
     `aux_scl`, `aux_boot0`, `aux_nrst`. `aux_spi_boot0` and `aux_i2c_boot0` become `aux_boot0`, because the two layouts
     run one after the other. `aux_servo` goes: `pwm_pin` of the aux servo is a pin number of the aux, not of the main. The
     case passes a constant. `test_imu.py` uses `aux_sda` and `aux_scl`, and `imu_sda` and `imu_scl` go.
   - The H723's bare roles are in `[boards.h723.harness.roles]`. The table `aux_roles` keeps meaning harness A.

     | Role | H723 pin | |
     |---|---|---|
     | `aux_sclk`, `aux_miso`, `aux_mosi` | `PE12`, `PE13`, `PE14` | SPI4, on the TFT header with nothing plugged in |
     | `aux_scl`, `aux_sda` | `PB10`, `PB11` | I2C2 |
     | `aux_cs0`, `aux_nrst`, `aux_boot0` | `PC4`, `PC5`, `PC3` | GPIO |
     | `pwm_busy` | `PA5` in place of `PB10` | TIM2 CH1. The encoder claims the timer alone, so SET answers UnitBusy *(checked in `hwcaps/src/checker.cpp`)* |

   - `h723_pins.py`: `BUS_PINS` gains these pins, with the vendor test. `PE12` to `PE14` get an exception from
     `BOARD_PINS`, as `CAMERA_I2C_PINS` has, and the inventory accepts them as unconnected.
   - `aux_bus_bench.run` takes pins and units from the adapter in place of `main='h723'`. `h723_layouts`, `IMU_MISSING`
     and the IMU step go; `HIL-IMU-MISSING` covers it on both boards, with stage and both models. The reset line, which
     only the H723's form set, is set on both. `--restore` and the command line for a run by hand stay.
   - `HIL-AUX-BARE`, `HIL-IMU-MISSING`, `S5-1-FUNCTION` (servo) and `HIL-CONFORMANCE-GPIO` lose their H723 gap.
   - **GPIO conformance:** the adapter picks pins and units for a module type from the declared unconnected pins. The S3
     keeps its order and units. The H723 needs a PWM pin with its timer, a servo pin, an encoder pair, SPI and I2C pins,
     found through `h723_pins`. It uses the pins that the inventory gives a drive case, not the raw list. Too few pins defer
     the case with the type named, as now. The refusal "the H723 runs pinless conformance only" goes.
   - `servo_smoke` takes the unit from the caller, as `motor_smoke` does. The no-motor case becomes one shared case,
     `HIL-MOTOR-FUNCTION`, and `test_h723_pins.py` keeps only the shared-timer case (`shared-timers`).
   - `docs/bench.example.toml`: the new roles on both boards, commented as the present ones are.
   - Tests: `test_h723_pins.py`, `test_inventory.py`, `test_conformance_unit.py` (pins for every GPIO type on both boards,
     too few pins), `test_aux_bus_bench.py`; a role on a harness pin is refused.
5. **OTA** (D-82, D-83).
   - The H723's pair is `normal` and image B (`variant`). `Board.build_ota_candidate` builds it, `check_ota_images` takes
     the project name from the adapter. When the recovery cases run too, image B is built once.
   - On the generic image the baseline is `generic` and the candidate is `ota-image` on `generic`. The refusal
     "OTA runs from the r8-xip normal image only" goes.
   - The recovery record names the pair that the current session may leave. `restore_board` brings the board to that pair's
     baseline and then to `normal`. The digests of both files are in the record and are checked before a write.
   - The H723's slot is only a generation bit (multi_controller/D-140). *(Check)* `is_home` and
     `require_campaign_state` against it: each finished install flips it, and a rollback goes back. An install that the
     loader finished alone must not be refused.
   - After the OTA case the H723 is in the boot that confirmed an update and has less stack left (D-60). It must
     reboot before another case, or the stack case fails.
   - The 1800 s limit of a pytest session must hold for the H723's normal session with `--long`. Estimate it from the
     table below and raise it if there is less than a third in reserve.
   - Tests: `test_ota_return.py` and `test_runner.py`, for both boards and for `generic`: a run cut off in each state
     comes back; an unknown image and a wrong digest are refused; the pair is built only when the case is selected.
6. **Depth and selection** (D-81, D-82, D-85).
   - **`full_only=True`** in the marker: `HIL-CAPTURE-MOCK`, `HIL-TESTGEN-MOCK`, `HIL-MOTOR-MOCK` and `HIL-UART-APP`.
     A run of named groups reports them as not run, "only in everything". `everything`, `--ids`, `--failed` and
     `--changed` run them. `HIL-MOTOR-STALL` is a safety case and stays in every run. An image that only left-out cases
     need is not built.
   - **`generic=True`** in the marker: `HIL-CORE-SMOKE`, `HIL-CORE-LAYOUT`, `HIL-IDENTITY`, `HIL-STACK-NORMAL`,
     `HIL-CLOCK`, `HIL-CAPTURE-MOCK` and `HIL-OTA`. Only these run on `generic`, by `everything`, `--generic` and
     `--changed`. No wired case does.
   - **`list`** and its JSON show both markers, as the booleans `full_only` and `generic` of each case. The date when a group
     last passed leaves the full-only cases out, and `everything` counts them. If a reader would break, raise the JSON's
     version.
   - **`--changed` on the H723,** only while T10a isn't on `main`: full-only cases and `HIL-OTA` come only when a short list
     of their own code changed. The other new cases join the present rules. The smokes and case files that the H723 now runs
     join `H723_PATHS`. The S3's rules select what they do today, apart from `generic`.
   - Tests: `test_selection.py`, `test_changed.py`, `test_list.py`, `test_events.py` (the recorded stream). The PR
     shows the old and the new selection for both boards: one path of every pattern, and the last 50 merged PRs. Every
     difference has its reason.
7. **What goes, ledger and docs.**
   - `h723_conformance.py`, `test_h723_time`, `test_h723_stack*`, `test_h723_motor_no_motor`. `test_h723_cdc` stays
     (`usb-link`). `test_h723.py` and `test_h723_pins.py` leave `BOARD_FILES` once they name no board, or stay with the
     reason: only capability cases are left in them.
   - `[retired]`: `HIL-H723-TIME`, `HIL-H723-STACK`, `HIL-H723-STACK-BENCH` and `HIL-H723-MOTOR`, each with the shared ID
     that replaces it on the H723, and `HIL-AFFINITY@esp32s3` with the stack cases. Then
     `python tools/hil.py ledger --write`. No gap may name T8 any more. The PR lists every ID that moved.
   - `docs/bench.md` (roles and pins, images, OTA, conformance by hand, times), `docs/development.md` (`--long`, depth),
     the READMEs of `host/test`, `host/test/hil`, `host/test/bench`, `tools/hilrun` and the H723 target,
     `other_checks.toml`, and the check `q1-lint-script-paths`, which names `h723_conformance.py`.
   - Notes in the roadmap: T9b (which bus cases run beside harness A) and T14 (the fixture cases no longer run on `generic`).
     T7, T9a and T10a run beside this phase and wouldn't read one: what they need is above.

## Estimated times

From the reports of 2026-12-28. The H723's new times are the S3's.

| | Before | After |
|---|---|---|
| Clock cases | S3 183 s, H723 373 s | about 160 s each |
| H723 cases added, without OTA | | about 8 min |
| H723 OTA | | 4 to 5 min |
| Cases on `generic` | 31 | 8 |

Size: about 2300 changed lines. Over 4000, stop and agree a split.

## Gate

The affected CI jobs; no `ci:full`. Label the draft `ci:affected` when Part 1 is done.

## Part 2: bench

S3 and H723, no motor or driver supply. Nothing new is wired. Both boards sit on the fixture, so B6 needs the
user's yes; the runs of unwired groups don't. The parallel phases share the boards: one session at a time on a board, and
no other Part 2 between B1 and B4, so that old and new are compared on the same bench.

- **B0. Inventory.** Use the layout that this branch reads: with T9a on `main`, its new file. The user looks at the H723:
  nothing in the TFT header, and `PE12`, `PE13`, `PE14`, `PB11`, `PC3`, `PC4`, `PC5` and `PA5` free. Then set the roles of
  step 4 on both boards. On the S3: `aux_boot0` on 14, `aux_nrst` on 15. `hil.py list` then defers no T8 case for a missing
  role. While harness A isn't wired, take its `aux_roles` out, or leave them: they don't overlap.
- **B1. Old cases,** once, from a checkout of `main` as it was before this PR, with the same firmware source and a bench file
  in the layout which that checkout reads (`DRIVELINK_BENCH_INVENTORY`):
  `run h723 core clock outputs`, `h723_conformance.py`, `aux_bus_bench.py --main h723`, `run s3 core clock buses`.
  The old aux script takes the pins of harness A, which must be free.
- **B2. H723,** twice: `run h723 core safety outputs buses clock update`, once more with the full-only cases by `--ids`.
  Put the stack marks in `stack_baseline_h723.json` after the first run; the second one is checked against them.
- **B3. S3:** `run s3 core safety outputs buses clock link update`. The loop attribution case passes twice. If its
  record doesn't name the loop, the gap stays with that reason and `HIL-WATCHDOG` as cover; that is no firmware change.
- **B4. `--long`,** once on each board: `run s3 clock --long` and `run h723 clock --long`. Same verdict as with 75 s.
- **B5. Cut-off OTA:** stop the runner during the OTA case on the H723, and on the S3 on `generic`, then `hil.py recover`.
- **B6. Both `everything`,** timed, after the user's yes: with `--confirm-pins`, or with T9a's confirmation.
- **B7. Close:** compare old and new in the PR, log the runs, look for open checks that they proved.

Each new case is also shown to fail once without what it proves, where that takes no firmware edit: the stall case without
its `bench-stall`, the OTA case with the baseline as candidate, the IMU and bus cases offline on a fake. Scratch edits
are never committed.

## Exit criteria

- The parity table has no gap marked T8. A gap that stays has a lasting reason.
- Every limit that differs between the boards stands in the adapter with its reason.
- The new cases passed twice in a row on the H723.
- Old and new form agree on the same firmware for each merged case.
- 75 s and 180 s give the same verdict on both boards.
- After a cut-off OTA run, `recover` restores both boards.
- The times of both `everything` runs are in the PR, before and after.
