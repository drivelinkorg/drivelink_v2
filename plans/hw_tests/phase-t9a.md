# T9a — Harness entries and wiring confirmation

[Roadmap](roadmap.md#t9a--harness-entries-and-wiring-confirmation) · Design [§6](design.md#6-wiring-confirmation),
[§12](design.md#12-fixture) · Decisions D-11, D-12, D-40, D-48, D-49, D-52, D-53 and D-86 to D-90 · Finding HWT-22.

The bench file names each harness and says which one is wired. The user confirms a harness once, and the
runner stores that for 12 hours. `--confirm-pins` goes from the runner and from pytest. The fixture's pin plan
for T9b, T11, T15 and T17 is agreed ([below](#the-pin-plan)).

**Two parts.** Part 1 is the code, in a cloud session without a board. Part 2 is the bench PC, with
`/bench-run`.

**Beside other phases.** T3, T7, T8 and T10a are open or may start at the same time. See [Merging](#merging).

## Part 1: steps

1. **The bench file** (D-87, D-88), in `host/test/bench/inventory.py`. The [format](#the-bench-file) is below.
   - `[harness.<name>]` holds `wired`, an optional `note`, and one table for each board with its lines. The S3's own
     `[harness]` and `[equipment]` move to `[boards.<s3>.harness]` and `[boards.<s3>.equipment]`, the places the H723 has
     today. Both mains go through one parser. `revision`, `[boards.<h723>.fixture]`, `[fixture.reset_targets]` and
     `[boards.aux.motor_roles]` go. A file in the old layout is refused with a message that names the new place.
   - A main's `Harness` has the lines of the wired harness that holds it, and that harness's name. Lines of a harness
     with `wired = false` are checked for their form and otherwise ignored.
   - **Effective unconnected pins:** `unconnected` lists the pins that nothing but a harness uses. The loader takes the pins of
     the wired harness out of it, for the drive roles and the pools. A case with a role on such a pin isn't run, and the
     reason names pin and harness (D-53).
   - **Refused:** two wired harnesses that share a main, an aux board or the fixture; a pin twice in one harness; a
     board that the file doesn't have; `led` or `reset_target` other than the present wiring; signal maps other than the two that the
     measured cases know; a pin that the board itself uses (camera pins as today).
   - **Tags** `fixture` and `aux-pair` come from the wired harness and are refused in `equipment.tags`. An S3 main with
     `aux_roles` is refused until T12.
   - **Run digest** (`Inventory.sha256`), one rule for all kinds: `[bench]`, the board's entry, the wired harness that holds it, the
     entries of that harness's other boards and, if it uses it, `[fixture]`. Notes don't count. Editing an unwired
     harness or another board that shares no harness changes nothing.
   - The present readers follow: `aux_hil_bench.py` (`h723_motor_pins` reads the parsed roles, not the file again),
     `aux_bus_bench.py`, `pin_drive_bench.py`, `h723_uart_bench.py`, `open_fixture_for_reset`, `h723_reach_dfu`, `list_boards`, `doctor.py`,
     `bench_port.py` and `bench_fw.py`. The last three read only board entries: check that.
   - The bare cases of `aux_hil_bench.py` and `aux_bus_bench.py` refuse, also with `--confirm-bare-board`, while a wired harness
     uses one of their pins, on both mains (D-53). `--restore` stays allowed.
   - Tests in `test_inventory.py`: every refusal above; the flag moves pins in and out of the pools on both mains; the
     digest's rule; the example file; the example with each harness wired.
2. **The confirmations,** `host/test/bench/confirm.py`, without a prompt or a print in it.
   - One file `confirm-<harness>.json` for each harness, in the folder of the shared `bench.lock`, not of a `--lock-path`: harness, digest,
     boards, whether it uses the fixture, `confirmed` and `expires` in UTC, `by` (`terminal`, `vscode`, `agent`).
   - **Digest of the declared wiring:** the harness's table, and for each of its boards the device ID, its loose pins and its
     equipment, and the fixture's identity. Not notes, ports or `wired`.
   - **Valid** when the harness is wired, the digest is the same, and the time is between `confirmed` and `expires` (12 h). A file
     that can't be read, or a time in the future, is not valid.
   - A command of the runner that finds an ended confirmation of a harness deletes it. So flipping `wired` there and back
     doesn't bring one back.
   - **`confirm`** first withdraws every other confirmation that shares a board or the fixture (D-48), then writes.
     Both under the guard that `lock.py` uses for its files. Refused: a harness that isn't wired, and one with a board that
     declares a motor or a driver supply (D-9, D-49).
   - **What a dialog needs,** as data: name, boards, lines (`board`, `pin`, `role`, `to`), the confirmations that it would
     withdraw, the hours. `to` names the fixture's pin or the aux's. The map from role to fixture pin is one table,
     which a test compares with `fixture/src/board_pins.hpp`.
   - Tests, `host/test/bench/tests/test_confirm.py`: valid, 12 h over, clock set back, each kind of changed line, note and
     port changed (still valid), withdrawal, two harnesses sharing a main, an aux board, only the fixture, or nothing; the order
     of withdrawal and write; a broken file; powered; not wired.
3. **`hil.py confirm`.**

   | Call | Does |
   |---|---|
   | `confirm` | Lists the harnesses: wired or not, boards, confirmed until when and by whom |
   | `confirm NAME` at a terminal | Shows the lines and what it withdraws, asks, and stores the yes |
   | `confirm NAME --by-agent` | Stores the yes that the user gave the agent in chat (D-40) |
   | `confirm NAME --client vscode` | The same for a dialog of the extension |
   | `confirm NAME --withdraw` | Deletes it. Always works, also while a run uses it |
   | `confirm [NAME] --json` | The dialog data and the state, with a version number. Stores nothing |

   - Without a terminal and without `--by-agent` or `--client vscode` it refuses and names the ways.
   - `status` and `status --all` show the state of each harness.
   - Tests: each row, and each refusal, in `tools/tests/hil/test_confirm.py`.
4. **Runs** (D-11, D-12, D-14, D-40, D-90).
   - Before the plan, a run that would start wired cases without a valid confirmation asks for it: at a terminal, or as a
     `question` event of the kind `wiring` for `--client vscode` (`person_present` decides). The choices are `confirm` and
     `skip`. The event has one more field, `harness`, with the dialog data; null for other kinds. One question for a
     harness, also when `all` runs both mains.
   - `skip`, another client and a run without a terminal start the rest. The wired cases are reported as not run, and the
     reason names the harness and the command.
   - Under the board's lock the run reads the confirmation again, writes it to `bench.confirmation` in the report and to
     `confirmation.json` in the run folder. `run.confirm_pins` goes. The report's schema number stays.
   - **During a run** the 12 hours no longer count, reruns included. A withdrawal or another harness's
     confirmation does: the runner looks before each pytest session with wired cases and before a pulse of the fixture in the
     restore. It then ends the run as an error with that reason and restores the board over USB.
   - `--confirm-pins` goes from `hil.py` and `conftest.py`. The runner gives its pytest the copy with a private option,
     `--confirmation FILE`, which needs `--lock-held` and is compared with the inventory. Direct pytest reads the stored
     one.
   - Direct pytest applies the runner's rule to the bare pin cases too (`unattended_pin_reasons`), which needs no flag.
   - `list` marks wired cases as now. `events.jsonl` is recorded again with a wiring question.
   - Tests: the gate's cases, on both mains, through the runner and in direct pytest; the question answered with each choice, a
     stop during the question, an agent's client, one question for two boards; a withdrawal between two sessions and before a rerun;
     12 h ending during a run; `confirmation.json` of another harness refused.
5. **Recovery** (D-52).
   - `recover` and the restore of a run use the USB routes without a confirmation.
   - `h723_reach_dfu` calls a function just before its first pulse, once it has seen the loader hold. With a valid confirmation
     the answer is yes. Without one, `recover` asks at a terminal, and that yes counts for this recovery only. Without a
     terminal it doesn't pulse, keeps the record, and says to confirm the harness and to recover again.
   - The recovery record and the locks don't change. Tests for the interrupted cases: a run killed in a wired case, then the
     confirmation expired, withdrawn, or the harness changed (the changed inventory is refused as today); CDC or DFU
     there, so nothing is asked; the hold with yes, no and no terminal.
6. **`GP28` is locked** (D-89): `Reserved` in `fixture/common/`'s pin policy, `test_pin_policy.cpp`, the table in
   `fixture/docs/protocol.md` §5. No message and no version number changes.
7. **The pin plan in the documents:** `fixture/README.md` (a table of the planned lines, with the phase that brings each) and
   `docs/bench.md`. Add the [levels](#levels), and the RP2350's output-low voltage from its datasheet, which wasn't read here.
8. **Documents and callers.** No file outside `plans/` names `hil.py … --confirm-pins` any more; `git grep` shows it.
   - `docs/bench.example.toml`: today's fixture harness of both mains, harness A, and the switch between them.
   - `docs/bench.md`: approvals (a yes covers a harness for 12 h, by D-11 and D-14; the table of wired runs), setup, recovery, the
     sections that name moved tables, the `v*` tag paragraph. Root `CLAUDE.md` (the approvals line), `/bench-run`,
     `docs/development.md`, both READMEs of `host/test`, `host/test/hil/README.md` (events, `confirm`), `firmware/targets/stm32h723/README.md`.
   - An agent asks in chat before each wired run unless the harness is confirmed. It never passes `--client vscode`.
   - `aux_hil_bench.py`, `pin_drive_bench.py` and `h723_uart_bench.py` keep their own questions and flags until T9b, T11 and T13a.
     The documents say so, and that a stored confirmation doesn't answer them.
   - `workflow.md`: the sentence "Until T9a stores confirmations" goes.

## Part 2: bench PC

- **B0. Prepare.** `python tools/hil.py recover` first shows that no recovery is pending. Write the new bench file as a copy
  beside the present one, by the [map](#from-the-old-layout). The present file stays as it is, because sessions on
  other branches read it. Use the copy through `DRIVELINK_BENCH_INVENTORY` for all steps. `doctor.py --for bench`, `status --all`
  and `confirm` read it. Flash the fixture (`bench_fw.py fixture`), and `GPIO_CONFIG` on `GP28` is refused.
- **B1. One confirmation, two runs.** **User:** check the wiring and confirm the harness at a terminal. Then `run h723 measured` twice
  without another question, and `run s3 measured` once on the same confirmation. All three reports hold it.
- **B2. Refusals.** Withdraw, then `run h723 measured` without a terminal: every case is not run, with the reason, and the board
  isn't touched. Change one line in the copy after a new confirmation: ended. Change it back: still ended.
- **B3. Recovery without a confirmation.** Kill a `run h723 core` during a case, with nothing confirmed. `recover` restores the board over
  USB and asks nothing.
- The question before a reset pulse is tested offline only. One row in the hardware log for each run of B1.

After the merge the user puts the copy in the place of the bench file. A branch without this phase can't read it: it
merges `main` first, or uses the old file through `DRIVELINK_BENCH_INVENTORY`. Keep the old file until the bench parts of T7, T8 and
T10a are done.

## Gate

- Affected CI jobs; no `ci:full`.
- Offline: no wired case starts without a confirmation, with an expired one or after a changed line; confirming a harness withdraws those
  that share a board or the fixture; recovery works after a confirmation has ended.
- Part 2. No limit and no case changes; the ledger stays as it is.

## Exit criteria

- One yes covers every wired run of a harness for 12 hours, and nothing drives a wired pin without it.
- Switching a harness is one line in the bench file and one confirmation.
- The old layout, `--confirm-pins` of the runner and of pytest, and D-70's rule are gone.
- A subagent has reviewed the PR and its findings are fixed.

**Size:** about 2,500 changed lines, half of them tests. D 6, I 9.

## Merging

The phases beside this one may merge first. Before Part 1 ends, and again before the PR is ready, merge `origin/main`:

- **T3** puts the ST-Link rescue at the end of `recover`. The order is then: USB, the fixture's pulse if allowed, ST-Link. A refused pulse
  goes on to ST-Link, which needs no confirmation (D-3). After taking T3 or T8 in, run the interrupted-run tests of all of them
  together. `swd.py` reads `is_powered()` and board entries.
- **T10a** rewrites `changed.py` and names `--confirm-pins` in its documents. It decides what is selected, this phase what may run.
- **T8** gives the H723's bare bus cases pins of their own in `[boards.h723.harness.roles]`, clear of harness A, and lets the inventory
  take the pins of the TFT header as unconnected. Keep both in the new layout. Its GPIO conformance picks its pins from the
  unconnected ones: it must get the list without the pins of the wired harness. T8 also records an OTA image pair in the recovery
  record, which the restore here keeps. Its documents and its Part 2 name
  `--confirm-pins`. Its B0 edits the PC's bench file, so B0 here copies the file as it is then.
- **T7** passes `--confirm-pins` after a dialog of its own for each run. Whichever merges second changes the extension to the question
  `wiring` and its `harness` field, and removes the option there, with its tests and the recorded stream. Closing the dialog
  means `skip`. In a merge conflict record `events.jsonl` again, never merge it by hand.
- **Decision numbers:** T3 has D-61 to D-63, T10a D-78 and D-79, T8 D-80 to D-85, T7 D-91 to D-93. If D-86 to D-90 are taken
  by then, renumber those of this PR.

## The bench file

Only what changes. IDs and pins as in the example file.

```toml
[boards.main.harness]            # the S3's loose pins, as the H723 has them
unconnected = [1, 2, 6, 7, 41, 42, 47]
[boards.main.harness.roles]
pwm = 6
[boards.main.equipment]
tags = ["bare"]                  # fixture and aux-pair follow from the wired harness
driver_supply = false
motor = false

[harness.fixture]                # today's wiring: both mains on the Pico
wired = true
note = "330 ohm in each line"    # optional, in no digest
[harness.fixture.main]           # a board of this file
reset_target = 0
fixture_roles = { pwm = 39, dir = 40, servo = 16, enc_a = 17, enc_b = 18 }
[harness.fixture.h723]
reset_target = 2
led = 26
fixture_roles = { pwm = "PD14", dir = "PC2", pwm_b = "PD15", servo = "PA3", enc_a = "PE9", enc_b = "PA9" }

[harness.a]                      # the standing aux harness; T9b wires it
wired = false
[harness.a.h723]
aux_roles = { aux_sclk = "PB13", aux_mosi = "PB15", aux_miso = "PB14", aux_cs0 = "PB12", aux_sda = "PB9", aux_scl = "PB8", aux_nrst = "PD10" }
motor_roles = { motor_pwm = "PD0", motor_dir = "PD1", encoder_a = "PE7", encoder_b = "PE8" }
# plus the fixture lines of the H723 as above, because A holds the fixture too
```

- A name is lower case letters, digits and `-`. `wired` and `note` can't name a board.
- A harness uses the fixture when one of its boards has `fixture_roles`, `reset_target` or `led`. A board needs the reset and the LED for
  `recovery`, and `fixture_roles` too for `measured`, as today. Which cases a harness allows follows from its lines; nobody lists them (D-90).
- A harness with `aux_roles` also holds the aux boards that `[boards.aux]` names: the F411 entry, the S3 aux, the peer. `[boards.aux]`
  itself stays as it is; T9b gives the aux its own entry (design §7).
- `[boards.h723.uart_link]` stays until T13a.

### From the old layout

| Old | New |
|---|---|
| `[harness] unconnected`, `[harness.roles]` | `[boards.main.harness]`, `[boards.main.harness.roles]` |
| `[harness] revision` | gone |
| `[harness.fixture_roles]`, `[fixture.reset_targets] main` | `[harness.fixture.main]` |
| `[equipment]` | `[boards.main.equipment]`, without `fixture` and `aux-pair` |
| `[boards.h723.harness.fixture_roles]`, `[boards.h723.fixture]` | `[harness.fixture.h723]` |
| `[boards.h723.harness.aux_roles]`, `[boards.aux.motor_roles]` | `[harness.a.h723]` |

The PC's present file declares `aux_roles` though nothing is wired there: they go to harness A with `wired = false`.

## The pin plan

Agreed on 2026-12-29 (D-86). The user wires `GP12`, `GP13`, `GP20` and `GP28` in one go for T9b. The fixture's firmware refuses
the first two, `GP28` from this phase on, and leaves `GP20` released.

| Pico | Line | Through | Used from | Firmware until then |
|---|---|---|---|---|
| `GP20` | S3 aux EN | 330 Ω | T11 | Reset target 1, released |
| `GP28` | F411 NRST | 330 Ω | T11, a new reset target | Refused (step 6) |
| `GP12` | SDA of the aux bus | 330 Ω | T15, hold | Refused |
| `GP13` | SCL of the aux bus | 330 Ω | T15, hold and release on its edges; T17, edge capture | Refused |
| `GP6`, `GP7`, `GP8` | The aux's motor PWM, DIR and servo, **in place of the S3 main's** `39`, `40`, `16` | 330 Ω | T17 | Capture channels 0 to 2 |
| `GP16` | SPI CS of the aux | 330 Ω | T17, edge capture | Refused |
| `GP17` | Control of a switch in the request line | – | T15, if a switch is at hand (D-45) | Refused |

- **Why `GP6` to `GP8` are shared.** A capture starts all its channels together only within one PIO block, which has four state
  machines. T17 needs PWM, DIR, servo and one bus line. `pio0` has the first three on `GP6` to `GP8`; its fourth, today
  the self-test's `GP2`, then watches `GP13` or `GP16`. A state machine can watch any pin. That is a change for T17.
- **Wires that move.** For T17 the three wires go from the S3 main to one aux, then to the other. The S3's `measured` cases can't run
  meanwhile. T14 comes before that. This is a harness of its own in the bench file.
- **`hil_automation` D** keeps `GP16` and `GP17` for the S3 main's UART. It and T17 are never wired together. If T15's switch takes
  `GP17` for good, D moves its line to another pin.
- `GP21` (the S3 aux's GPIO0) stays free: no planned case needs it.

### Levels

A held line is a divider of the pull-up and 330 Ω, plus what the Pico's output keeps (not in the numbers).

| Line | Pull-up | Level when held | Lowest limit on the line |
|---|---|---|---|
| SDA, SCL | 2 kΩ | 0.47 V | 0.83 V: S3 `VIL` 0.25 VDD. F411 and H723: 0.99 V, 0.3 VDD |
| F411 NRST | 30 kΩ inside at least; 10 kΩ if the board has one | 0.04 V; 0.11 V | 0.99 V, 0.3 VDD |
| S3 aux EN | 10 kΩ on the devkit | 0.11 V | 0.83 V, `VIL_nRST` 0.25 VDD |

- **Read in the datasheets:** ESP32-S3 v2.2, tables 5-4 and 2-13 (EN low for at least 50 µs); STM32F411 DS10314 Rev 8, tables 53 and 56
  (pull-up 30 to 50 kΩ, a pulse of 300 ns is never filtered); STM32H723, table 51.
- **Not checked:** the pull-ups and capacitors on the two boards, and the RP2350's output-low voltage. SDA and SCL leave about 0.35 V for
  it. The capacitor at an EN or NRST discharges through 330 Ω, so a pulse lasts milliseconds, not microseconds.
- **To measure** with a meter when the lines are wired: T9b the released levels, T11 and T15 the held ones. A pull-up under 1 kΩ on the bus
  would lift the held level over 0.8 V: not with this resistor.
- **RP2350-E9:** a released line keeps its input buffer off, as the reset lines do. `GP13` and `GP16` need theirs on to capture: the bus's
  2 kΩ and the driven CS are far stronger than the leakage.
