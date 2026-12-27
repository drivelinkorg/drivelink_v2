# Hardware tests — Planning agenda

Working page for the design discussion. It is frozen once the design is agreed.
Answers go to [decisions.md](decisions.md); the evidence is the
[audit](README.md). Until the user gives the go-ahead there is no design or roadmap.

**To resume:** take the first topic below that isn't `decided`. Settle it, write it
down here and in `decisions.md`, commit, then start the next.

## Topics

| # | Topic | Findings | State |
|---|---|---|---|
| 1 | Approval: scope of a wiring confirmation, option bytes, what starting a task approves | HWT-22, 05 | decided (D-11 to D-14) |
| 2 | Boundaries with `hil_automation` D and E, `aux_controller` 12, `static_analysis` Q8 and the open checks | HWT-05, 17 | decided (D-15, D-16, D-20) |
| 3 | One front end: how the aux cases and other bench scripts enter the runner | HWT-13, 05, 06, 07, 25 | decided (D-17 to D-19) |
| 4 | Main-controller parity: board adapter, capabilities, which behaviors on both | HWT-01, 02, 03, 04, 24 | decided (D-21 to D-23) |
| 5 | ST-Link: telling the probes apart, tool, uses | HWT-14, 15, 16 | decided (D-24 to D-27); the second probe is still to be seen |
| 6 | Aux matrix: supported pairs, which case runs on which pair, stand-ins for hands | HWT-05, 06, 16, 17 | decided (D-28 to D-31) |
| 7 | Selection, test depth and run time | HWT-08, 09, 10, 11, 12, 29 | decided (D-32 to D-35) |
| 8 | VS Code: the Testing panel | HWT-21, 13 | decided (D-36 to D-42) |
| 9 | Retiring the schedule, the private repository, evidence | HWT-18, 19, 20, 25, 26 | decided (D-43, D-44) |
| 10 | Equipment to buy, parallel runs, GUI and ROS tests, unstable cases | HWT-17, 23, 27, 28 | decided (D-45 to D-47) |

## Common causes

The 29 findings come mostly from four causes. One change for each is the aim.

| Cause | Findings | Direction |
|---|---|---|
| Nothing separates the behavior under test from the board | HWT-01, 02, 03, 04, 06, 24 | One adapter for each board; cases name the capabilities they need |
| A person stands in for equipment | HWT-05, 14, 15, 16, 17, 22 | One interface for bench actions (reset, flash, erase, hold a line, read a level) with ST-Link, the main, the fixture or a person behind it |
| Each phase built its own tool | HWT-07, 13, 18, 19, 20, 21, 25, 26 | One command with shared lock, recovery and report code |
| Every run has the same depth | HWT-08, 09, 10, 11, 12, 29 | Better selection and a stated depth |

HWT-23, 27 and 28 stand alone.

## Facts checked for the design (2026-12-27)

`main` is at `f4606cb9`: the audit itself is the only change since `d5d388d0`.

- **Clock window (audit D2).** A prefix of a recorded `time-sync` run is what a
  shorter run would have recorded. Replayed over 105 retained 180 s runs (43 S3, 62
  H723) with the limits of `time_smoke.py`:

  | Window | Result | Largest slope difference to the full run |
  |---|---|---|
  | 45 s | 5 runs have too few held-out samples | 3.7 ppm |
  | 60 s | All pass | 2.9 ppm |
  | 75 s | All pass | 1.4 ppm |
  | 90 s | All pass | 1.5 ppm |
  | 120 s | All pass | 1.1 ppm |

  Limit: no retained full run failed, so this shows that a short run is stable, not
  that it finds every fault a long one would.
- **H723 fixture clock case (audit D5).** `test_h723_fixture_cross_clock` sleeps a
  fixed 60.5 s to satisfy its own 60 s minimum. No reason for not counting session
  time was found in the code.
- **ST-Link identity.** The inventory already holds the 96-bit UID of both STM32
  boards as `device_id`. Reading the UID over SWD before any write identifies the
  board behind a probe, whatever serial the probe reports. Still to check on the
  bench: that both probes can be opened while connected together.
- **Fixture pins.** Free or reserved but unused on the Pico: GP28, GP12/13 (IMU
  target), GP16/17 (UART). Holding SDA or SCL low needs two open-drain lines, much
  less than decoding the bus.
- **Work in flight.** `static_analysis` Q8 is a planned bench run of all suites and
  aux cases, after Q7b–Q7e. PR 503 (`code_duplication` X9b) and PR 510 (Q7b) are
  open. `aux_controller` 12 is paused; `hil_automation` D and E are planned.

## Topic 1 — Approval

Findings HWT-22, 05; open questions Q1a, Q2a, Q6 (last part); issue #433.

**Scope of one wiring confirmation**

| Option | Benefit | Cost and risk | Coverage and later controllers |
|---|---|---|---|
| A. Every case, as today | Freshest answer | The same question for each case; blocks any group run | Aux cases stay rare |
| B. Every run, whatever number of cases it has | Simple, no stored state | A rerun after a fix asks again | Groups become possible |
| C. **A session:** stored by the runner for one named harness. It ends when the declared wiring changes, after a time limit, or when the user withdraws it | Reruns need nobody | A change of the wires that nobody declares is missed until the limit | Same rule for every new pair |
| D. An electrical check in place of the question | No question | Can't prove that a wrong line isn't driven; against D-2 | – |

Recommended: C, with the confirmation recorded in each report. An electrical check
may be added as a help, never as the proof.

**Same question for the fixture harness.** The S3 fixture suite runs without a
question, the H723's needs `--confirm-pins` for each run. Same instrument, both
qualified. Recommended: one rule for both, the session confirmation of C.

**What starting a task approves.** Recommended: starting a run is the approval for
what the runner prints that it will do, apart from the wiring question. An agent may
start any run on unwired boards; for a wired one it asks the user in chat.

**Option bytes.** Recommended: never written by a tool or an agent without a question
that names the bytes, as multi_controller/D-77 says; the shared SWD code refuses them.

## Topic 2 — Boundaries with other work

Findings HWT-05, 17; open question Q11.

What the neighbours still plan:

| Where | Content | Needs |
|---|---|---|
| `hil_automation` D | Emulators: motor plant, BNO055, UART endpoint | New fixture features |
| `hil_automation` E | Fixture holds SDA or SCL, cuts a request, injects a bad reply, and decodes 10 MHz SPI and 400 kHz I2C; prompts become fixture actions | Holding a line is small. Decoding is the hard part (difficulty 8) |
| `aux_controller` 12 | The device checks its phases 9c, 9d and 11 left open, the captured timing, then the powered closed loop | E for the captures, a motor for the rest |
| `static_analysis` Q8 | One run of every suite and the aux cases on one commit | Q7b to Q7e; bench hands |

**`hil_automation` E and `aux_controller` 12**

| Option | Benefit | Cost and risk |
|---|---|---|
| A. Move both here in full | One owner of the aux harness | This initiative grows by the bus decoder and the powered tests, which its goals don't need |
| B. Leave both, build only the runner here | Smallest scope | Bus-fault cases keep needing a finger on the wire until E |
| C. **Split by need.** Here: aux cases in the runner, replacing prompts, holding lines through the fixture, and the open device checks. E keeps capture, decoding and injected replies. Phase 12 keeps captured timing and the powered acceptance | Hands-free aux tests early; the hard part doesn't hold them up | Two roadmaps to edit in the plans PR |

Recommended: C. D stays as it is: it adds product coverage, not test structure.

**`static_analysis` Q8**

| Option | Benefit | Cost and risk |
|---|---|---|
| A. Q8 as planned, with the present tools | Closes that initiative soonest | About a day of hands on F411 buttons, repeated for this initiative |
| B. **Q8 after the first phases here** (ST-Link, aux cases in the runner) | One bench session proves both: the changed firmware and the new runner. Little manual work | `static_analysis` stays open longer. A failure could come from either side |
| C. Move Q8 here | One plan | Mixes two gates |

Recommended: B, with the old script run once beside the runner for each pair, so that a
failure can be placed.

**Open checks.** Device-side checks that only wait for bench time or a probe are closed
by phases here; those that need a capture, a scope, a motor, a sensor, a Pi or another
board stay where they are.

**Answer:** A for E and phase 12, B for Q8. The bus decoder and the powered tests go
into late phases, so that they don't hold up the hands-free aux cases.

## Topic 3 — One front end

Findings HWT-13, 05, 06, 07, 25.

**How the aux cases enter the runner**

| Option | Benefit | Cost and risk | Coverage and later controllers |
|---|---|---|---|
| A. Leave the script, document it better | No work | Prompts, lock bug family and separate report stay | None |
| B. `hil.py` starts the script as a child and converts its report | Small | Two recovery files, two safety rules, no rerun; every new case needs both sides | Weak |
| C. **pytest cases that call the script's existing bodies**, as the S3 smokes are wrapped today. The runner gives them locks, recovery, rerun, restore and the report; the script's own `main`, report and recovery file go away once every case has moved | One set of safety rules; the working test bodies stay | The runner must hold two boards; done in steps, case group by case group | A new aux adds data, not a script |
| D. Rewrite the aux tests | Cleanest | Throws away the most productive tests | Risky |

Recommended: C.

**The other bench scripts**

| Program | Proposal |
|---|---|
| `pin_drive_bench.py` | Its hands-free cases become runner cases; its SWD reader becomes the shared ST-Link module |
| `h723_uart_bench.py` | Its steps become a `uart-link` group; K1 gesture stays an attended case |
| H723 startup images, F411 hang image | Runner cases (topic 4) |
| `h723_conformance.py` | Removed: the runner has the same case |
| `aux_bus_bench.py`, smokes | Stay as the bodies that cases wrap |
| USB-loss disarm, power cuts, K1, meter readings | *Attended* cases: listed with the rest, start only with a person at the terminal |
| GUI, Pi, ROS and robot checks | Stay documented; `hil.py list` shows them with their command (topic 10) |

**Finding and selecting.** `hil.py list` prints every case with board or pair, wiring,
attended or not, typical time, and when it last passed on which commit. It is generated
from the markers and the reports, so no page has to be kept by hand.

**Names.** Suites are named after history (`bare-bench` is an image, `nightly` is
started by hand). Proposal: name groups by what they test, and wiring and depth
separately:

| Axis | Values |
|---|---|
| Target | `s3`, `h723`, `all`, or a pair such as `h723+f411:spi` |
| Group | `core`, `safety`, `outputs`, `clock`, `update`, `recovery`, `measured` (fixture), `aux`, `uart-link`, `everything` |
| Depth | `normal`, `long` (topic 7) |

**Size of the runner.** `tools/hil.py` has 1506 lines. Selection, board handling and
reports move to their own modules when a phase needs to change them; the run loop stays.

## Topic 4 — The same tests on both mains

Findings HWT-01, 02, 03, 04, 24; open question Q8.

**What ties the S3 cases to the S3** (checked at `f4606cb9`):

- The raw smokes open a serial port at a fixed baud; only `smoke_core_firmware.py:50`
  asserts an S3 identity. The other cases build a serial endpoint themselves (18 places
  in 11 files) in place of the `device` fixture, which already handles both boards.
- The stall, crash and watchdog cases need the S3's `bench` image. The H723's `crash`
  image has the same `BenchCrash` and `BenchStall` injectors, but the marker rules
  allow only `normal` on the H723.
- So most of the gap is access, not test logic.

**Structure**

| Option | Benefit | Cost and risk | Later controllers |
|---|---|---|---|
| A. Opt S3 cases into the H723 one by one | Smallest steps | The board checks stay in the cases | A third main repeats the work |
| B. **A board adapter, and cases that name capabilities.** The adapter gives endpoint, reboot, pins by role, images by purpose (`normal`, `fault`, `update-pair`), flash and recovery. A shared case runs on *every* main unless it names a capability the board lacks | Gaps become visible instead of silent; one body for each behavior | Touches the harness that guards the bench; the offline harness tests must hold it fixed | One adapter and an inventory entry |
| C. Only the safety gaps, no structure | Fastest | Drift goes on | The third copy |

Recommended: B, built from code that exists, in this order: endpoint and images first
with the H723 safety cases on top, then the other shared cases, then the fixture suites.
An offline test registers a made-up third board and checks that every shared case is
selected for it and that no case file names a board kind.

**How much runs on both.** The shared S3 cases add about 5 min to an H723 run (*estimate*
from the S3 times); topic 7 can win back about 4 min there.

| Behavior | Both mains | Reason |
|---|---|---|
| Stall, crash record, watchdog, safe mode; arm, disarm, timeouts | yes | Safety, and the platform half differs |
| Layout, SAVE, REVERT; OTA with confirm and rollback | yes | Storage and update backends differ |
| Command sources and link timing; absent IMU; aux bus without a peer; GPIO conformance | yes | Drivers and scheduler differ |
| Capture, test generator, mock motor | yes in a full run | Buffers and rates differ; lower value |
| Loop placement, MCPWM and LEDC pools, UART rate trial, shared timers, loader recovery | own board only | The capability exists on one board |

**Reading the H723 fault images.** The crash record over the link is the verdict, as on
the S3. The fixture's LED read serves where the app can't answer. ST-Link reads are for
diagnosis, not for the verdict, because a halt changes watchdog behavior.

**Fixture suites.** Two modules, about 700 near-parallel lines. Merge the bodies onto the
adapter with a channel map and stated limits for each board, and requalify both once. The
runs must show the same measurements within the present limits before the old file goes.

**S3 OTA.** The runner builds the image pair, as it does for the H723, and the case joins
`update`. No choice to make.

## Topic 5 — ST-Link

Findings HWT-14, 15, 16.

**Facts checked (2026-12-27)**

- `STM32_Programmer_CLI --help` (the installed one): a probe is chosen by `sn=` or by
  `index=`, default 0. ST says not to combine them
  ([command lines](https://dev.st.com/stm32cube-docs/prog/2.23.0/en/docs/markup/CubeProg_Command_Lines.html)).
  An index can change when a probe is plugged in again
  ([forum](https://community.st.com/t5/stm32cubeprogrammer-mcus/stm32cubeprogrammer-cli-lack-of-options/td-p/396105)).
- OpenOCD has `adapter usb location`
  ([manual](https://openocd.org/doc-release/html/Debug-Adapter-Configuration.html)). No
  source confirms it for two ST-Links with one serial: **to test on the bench**.
- `UID_BASE` is 0x1FF1E800 on the H723 and 0x1FFF7A10 on the F411 (`vendor/` headers).
  The inventory's `device_id` is that UID.
- The F411 bootloader treats an NRST pulse (`PINRSTF` alone) differently from other
  resets (aux_controller/D-26). A software reset over SWD sets another flag, so it can't
  stand in for the button.

**Telling the probes apart**

| Option | Benefit | Cost and risk |
|---|---|---|
| A. By serial, as the code does now | Usual way | Fails if both clones report `000000000001` |
| B. By index or USB port in the inventory | Works with equal serials | Changes when a cable moves |
| C. **By the chip behind it:** try each probe, read the UID, use the one that matches the inventory's `device_id`. No match: refuse, nothing written | Can't write to the wrong board, whatever the probes report; no new inventory entry | About a second for each probe; needs both probes to open at once |
| D. Buy two probes with real serials | Also better signals | Money; the UID check is still wanted |

Recommended: C, with the read done before every write. D only if the bench shows that the
clones can't be opened together or lose data.

**What the probes do**

| Use | Proposal |
|---|---|
| F411 flash, bootloader and record; F411 hang image | ST-Link becomes the default route. ROM DFU stays as its own case |
| H723 flash before tests | Stays OTA: it tests the update path (D-10) |
| H723 rescue, old loader for `h723-loader-pairing` | ST-Link, offered by `hil.py recover` after the present ways fail |
| Failure evidence | When a board stops answering: read PC, fault registers, reset flags and the crash record before recovery, into the report |
| Register reads of the pin drive cases | The shared module, moved out of `pin_drive_bench.py` |
| Verdicts of watchdog, stall and timing cases | Never by halting |
| Debugging from VS Code | OpenOCD configurations for both chips, like the S3's JTAG set |

**Bench measurements before relying on it** (audit M1 to M5): both probes listed; the UID
read through each; 20 flash cycles for each board at a few speeds; the effect of a 10 s halt
on the watchdog. About 30 min, both probes connected, no wiring question.

**Bench look, 2026-12-27 21:50, read-only.** The user reports the second probe connected and
won't buy genuine ones. This PC shows **one** ST-Link: serial `000000000001`, firmware
V2J38S7, on the bus since 17:53. `index=1` answers "only 1 probe detected". Through the
visible one, hot-plug at 5 to 4000 kHz gives "Unable to get core ID" at 3.29 V, with the
H723 running on COM10 and the F411 unplugged. Open: whether both are plugged in and Windows
drops the second for its equal serial, or this is the second alone. The user says both are
plugged in and neither is wired to a board. The USB hubs report one ST-Link and no port
with a failed device, so the second probe doesn't reach the PC at all (cable, port or
probe). It is not a serial conflict. **Still open for the bench:** the second probe's
serial, and whether both work together.

## Topic 6 — Aux matrix and stand-ins for hands

Findings HWT-05, 06, 16, 17; open questions Q5a, Q10.

**One harness that stays wired.** `docs/bench.md` already lets the F411 keep its SPI wires
and its reset line while it shares the I2C bus with the S3 aux; the F411's image picks its
bus. So these can stay together:

| Harness | Wires | Covers |
|---|---|---|
| A (standing) | H723 with the F411 on SPI and I2C, the S3 aux on I2C, and the fixture | H723 × F411 on both buses, H723 × S3 on I2C, two aux on one bus, all H723 fixture cases |
| B | SPI wires moved from the F411 to the S3 aux | H723 × S3 on SPI |
| C | S3 main with an aux | S3 × S3, S3 × F411 |

**Which case runs on which pair.** The full product is near 100 runs before rates. Each
case states what it exercises, and that gives its pairs:

| Kind | Cases | Runs once for each | Runs |
|---|---|---|---|
| Pair | `steady`, `hello`, disarmed closed loop | supported pair and bus | 3 × 8 |
| Aux | `reset`, `watchdog`, `link-loss`, `reject`, `peer`; F411: `boot`, `hold`, `update`, `recover` | aux and bus, on one main | about 25 |
| Main bus driver | `sda-held`, `sda-release`, `scl-held`, `i2c-abort`, `request-cut` | main and bus, with one aux | about 12 |

About 60 in place of 100, and a third aux adds about 20, a third main about 18
(*estimates*). A changed path selects by kind too. Coverage that this drops: an aux fault
that shows only with the second main, or a main bus fault that shows only with the second
aux. `steady` on every pair is the net for both.

**Pairs**

| Option | Cost and risk |
|---|---|
| A. All four, S3 × F411 included | One more pair on harness C: three cases for each bus |
| B. Without S3 × F411 | Untested combination, though both halves are tested; the code would still allow it |

Recommended: A, with S3 × F411 as `steady` and closed loop only.

**Stand-ins for hands.** Cases ask a *bench action* for an effect, and the inventory says
who provides it. A person stays the fallback, and the report names who did it.

| Action | Today | Provided by |
|---|---|---|
| Flash an aux, erase its record | BOOT0 and NRST buttons | ST-Link (F411), esptool (S3) |
| Unexpected aux reset, hold in reset | Finger on the button | Fixture reset line: one wire to each aux. The fixture already has the S3 aux target; the F411 needs a second. A real pin reset, unlike SWD |
| F411 BOOT0 for the ROM recovery | Button at the right moment | The main's `boot0` wire with a pull-down (feature under test) |
| Hold SDA or SCL low, cut the request | Finger or wire | Fixture lines, open-drain; the cut needs a switch in the line |
| Read a level | Meter | The main's own pins, already wired to the F411's motor and encoder lines |
| Power cycle | Pull the plug | Topic 10 (switched USB) |
| Waveform | Scope, absent | The fixture's bus capture, late phase |

**Verdicts.** 19 runs with good device checks stay "pending" for a trace that this bench
can't take. Proposal: the device checks give the verdict, and the report lists the
waveform as "not measured", with `aux-scope-waveforms` still open for it.

## Topic 7 — Selection, depth and run time

Findings HWT-08, 09, 10, 11, 12, 29; issue #512.

**Facts checked (2026-12-27)**

- Starting `drivelink-cli` costs 17 ms (25 starts of the CLI kept with run
  `20261226-111113-7dd33e5`). The about 2,200 calls of an S3 `bare` run spend 38 s of 770 s
  on it. The transcripts hold no time for each command.
- `tools/validation/checks.py` already maps every path to the builds it enters: `fw-s3`,
  `fw-h723`, `aux-f411`, `aux-s3`, `fixture`. It decides CI today.

**Selection**

| Option | Benefit | Cost and risk |
|---|---|---|
| A. Repair the hand-written lists | Smallest | They drift again with each new board |
| B. **Two steps.** The board comes from the CI map: a path that enters no H723 build selects no H723 case. The group comes from one table of areas (motor, servo, bus, update, link …). A changed test file selects the cases that import it | The board part can't drift; a new board brings its build | The area table is still written by hand; an unknown path selects everything for its board |
| C. Everything from compiler dependency files | Most exact | Needs a build first; core headers reach everything anyway |

Recommended: B. A path that no hardware test covers is reported as such, not ignored.
Offline tests compare old and new selection over the last 50 merged PRs, and each case
that is no longer selected gets a reason.

**Depth**

| Item | Now | Proposal | Coverage |
|---|---|---|---|
| Clock (HWT-09) | S3 180 s idle; H723 180 s idle and 180 s traffic | 75 s idle and 75 s traffic on both; 180 s with `--long` | The replay gives the same verdict in all 105 runs. S3 gains the traffic run |
| H723 fixture clock case | Fixed 60.5 s sleep | Counts the session time, as the S3 case does | Same 60 s window |
| Source timing 2 × 35 s, stack windows 35 s | Fixed | Keep | No evidence yet that shorter is enough |
| Duplicate loop placement (HWT-29) | Twice on the S3 | First case only on vdev | None lost: the second contains it |
| Generic S3 image (HWT-11) | Every normal case again | Boot, storage, stacks, clock, OTA: the cases that memory and flash modes can change. When a path of `AFFECTED_GENERIC` changed, and in `everything` | An image-only fault in another case would be missed; none was ever seen |
| UART HIL app (HWT-12) | In `nightly` | Only when transport code changed, and in `everything` | Same cases, run less often |
| Many CLI processes (HWT-10) | About 2,200 a run | Leave: small gain, and it would hide reconnect faults | – |
| Guard before and after each case (HWT-10) | About 0.9 min a run | Leave: it names the case that left the board dirty | – |

*Estimates*: S3 normal run 13 → about 12 min with the added traffic run; H723 9 min →
about 10 min with all shared cases in; S3 with generic 33 → about 18 min.

## Topic 8 — VS Code tasks

Findings HWT-21, 13; open question Q6.

A task can ask with a fixed list or a text box; a script can't fill the list. A task
terminal is a real terminal, so prompts work there.

| Option | Benefit | Cost and risk |
|---|---|---|
| A. One task for each run (about 25) | One click | A long list to keep for each new board |
| B. **About nine tasks with pickers**, and a menu from the runner for single tests | Short list; the menu is always current, since the runner builds it | One or two questions for each start |
| C. Test Explorer with pytest | Familiar tree | Skips the runner's build, flash and restore |

Recommended: B. Every task calls `tools/hil.py`, so an agent and a person run the same
command. A unit test keeps the pickers equal to the runner's targets and groups.

| Task | Asks |
|---|---|
| Hardware: run group | Target, group |
| Hardware: run changed | – (compares with `origin/main`, working tree included) |
| Hardware: pick tests | The runner's menu: filter, choose one or more |
| Hardware: run everything | – |
| Hardware: repeat last failed | – |
| Hardware: status | – |
| Hardware: confirm wiring | Harness |
| Hardware: recover | – (finds the interrupted run itself) |
| Hardware: last report | – |

**Both boards.** `all` and "everything" take the boards that are connected and list the
absent ones as not run. In order at first. Running S3 and H723 at the same time saves
about the shorter run, but the fixture is shared and nobody knows yet whether it disturbs
timing cases (audit M8).

**Answer:** no tasks. The user wants hardware tests in the built-in Testing panel, and is
thinking about every other test there too (D-36).

### The Testing panel

**Facts checked** in the installed Python extension 2026.14.0
(`python_files/vscode_pytest/`):

- It lists tests with a plain pytest collection, and runs the chosen ones by passing their
  node IDs to `pytest.main` in one process.
- It takes results from the hooks `pytest_report_teststatus` and
  `pytest_runtest_protocol`. So reports that arrive from elsewhere can be shown.
- That process has no terminal to ask in: a prompt would hang or fail.
- Plain pytest skips the runner: no build, flash, rerun or restore.

**How hardware tests run from the panel**

| Option | Benefit | Cost and risk |
|---|---|---|
| A. **A bridge in the HIL `conftest.py`.** The tree shows each case once for each target, such as `test_safety.py::test_stall[h723]`. Running them hands the IDs to `hil.py`, which locks, builds, flashes, runs and restores as always; each result goes back to the panel as it comes | Small; runner, agents and panel share IDs and rules | "Changed paths" has no button: it stays a command. To prove early that replayed results show up |
| B. The runner becomes a pytest plugin | One process | A rewrite of the code that guards the bench; a killed panel run would kill the restore too |
| C. Our own VS Code extension | Buttons for changed paths, progress, any framework | A new TypeScript component to maintain and install |

Recommended: A. The runner is a separate process, so when the panel's Stop button kills
pytest, it notices and still restores the board.

**Questions without a terminal.** The runner opens a small window on the bench PC: which
harness, what will be driven, "the wiring is right" or cancel. It works the same from the
panel, a terminal and an agent, and an agent can't answer it. `hil.py confirm` does the
same from a terminal. Attended cases use the window for their steps.

**Other tests in the panel.** Python tests (unittest and pytest) can share the same pytest
collection. The C++ tests are CTest entries, which CMake Tools can show; one entry is a
whole program today, not one test case. That is software-only work with its own questions.

**Answer:** C, our own extension (D-38); ask above a few minutes (D-39). The wiring
question was skipped, because the answer depends on the extension. All tests in the panel
come later, here or in another initiative.

### The extension

**Facts checked (2026-12-27)**

- VS Code runs an unpacked extension from `.vscode/extensions/` of a trusted workspace,
  for that workspace only, since 1.89
  ([notes](https://code.visualstudio.com/updates/v1_89)). This PC has 1.151. No package,
  no marketplace; each developer accepts it once under "Workspace Recommendations".
- The [Testing API](https://code.visualstudio.com/api/extension-guides/testing) gives an
  extension its own tree, several run profiles, tags for filtering and a cancel signal.

**Split of work.** The extension only shows and starts; every rule stays in `hil.py`, which
gains `list --json` and a stream of events for each run. Agents and terminals use the same
commands, and the extension can't get ahead of the runner.

| In the panel | Source |
|---|---|
| Tree: target, group, case, with the last verdict and typical time | `hil.py list --json` |
| Run, run long, run changed, run everything, repeat failed | Run profiles and buttons that start `hil.py run` |
| Live results, log, evidence folder, failure at its line | The event stream |
| Stop | Asks the runner to stop: it restores the board, then ends |
| Status, confirm wiring, recover | Commands of the extension |

| Language | Benefit | Cost and risk |
|---|---|---|
| A. **Plain JavaScript with checked type comments** | What is in the repository is what runs; no build, no compiled copy to keep equal | Types are a little clumsier to write |
| B. TypeScript | Usual for extensions | Compiled files must be committed or built by every developer |

Recommended: A. CI checks the types and runs the extension's logic against a fake runner.

**Wiring question.** Started from VS Code: a dialog in the editor. From a terminal: a prompt
there. An agent: asks in chat, then records the answer with `hil.py confirm`, which notes
that an agent entered it.

**Every other test in the panel.** Same extension, one more source for each framework:
Python (unittest and pytest), C++ (doctest and Qt list their cases by name), vdev.
Recommended: the last phases here, optional, since the extension is then fresh and nothing
waits for them.

**Answer:** TypeScript, but without the build (D-41). Tested 2026-12-27 with `Code.exe` as
Node: 24.22.3, type stripping on, a `.ts` file with typed imports loads through `require`
and `import`. Not tested yet: a real extension host with the `vscode` module. That is the
first step of the extension's phase. Node's limits: no enums, namespaces or parameter
properties, and no files below `node_modules`
([Node](https://nodejs.org/en/learn/typescript/run-natively)).

## Topic 9 — Schedule, private repository, evidence

Findings HWT-18, 19, 20, 25, 26; open questions Q3, Q9.

The schedule ends (D-5). It is still on: the variable `HIL_NIGHTLY_ENABLED` is `true`.

**The private repository** `drivelink-hil-ops` holds the schedule, a manual start from
GitHub (last used 2026-12-08), the runner's registration, artifacts for 30 days and the App
that comments on PRs. It exists because a public repository must not run PR code on the
bench PC.

| Option | Benefit | Cost and risk |
|---|---|---|
| A. **Retire it:** variable off, runner service removed, App key revoked, repository archived with its open PR closed | Nothing left to maintain; no service that can take the bench; one key less | No start from another place, except through a Claude session on the PC |
| B. Keep the manual start | Remote runs | Service, App and a second repository for something unused |

Recommended: A. `hil.py` then loses `--build-host` and `--ci-result`, and `release-check`
goes too (D-4), since it reads a suite that no longer exists. The user does the steps on
GitHub and the PC's service; an agent prepares the list.

**A reminder in its place.** `hil.py status` and the panel show for each board and group when
it last passed and how many commits ago. Nothing starts by itself.

**Evidence.** Reports get one format with times, also for aux runs. The raw folders stay in
`C:/hil/state`.

| Option | Benefit | Cost and risk |
|---|---|---|
| A. As now: keep everything on the bench PC | No work | No backup; grows without limit |
| B. **Compact summary in the repository, raw data pruned:** the hardware log row stays; raw folders older than 90 days are removed by a command, except failures and runs that an open check names | Clear rule | Old raw traces are gone |
| C. Copy raw folders elsewhere | Backup | Needs a place; contains device IDs |

Recommended: B, pruning only when the user runs the command, with a list first.

## Topic 10 — Equipment, GUI and ROS, unstable cases

Findings HWT-17, 23, 27, 28; open question Q7.

**Power cuts.** Needed by the F411 `boot` case (power-up half), `h723-install-power-cut`
and little else. A debugger or NRST can't stand in (D-10).

| Option | Benefit | Cost and risk |
|---|---|---|
| A. **Stay by hand,** as attended cases | Nothing to buy; a few minutes, rarely | Not in unattended runs |
| B. USB hub with switchable ports (about 30 to 60 EUR, *estimate*) | Power cycle for all USB-powered boards | The F411 also gets current through its bus wires; must be proven for each board |
| C. Load switch driven by the fixture | Exact cut time during an install | Wiring and a small board |

Recommended: A now. The power action exists in the interface, so B or C needs no new test.

**Second fixture, logic analyzer, scope.** None. The fixture's bus capture (D-15) gives
digital timing. Analog edges stay with the scope checks.

**GUI, agent, ROS.** Two GUI functions are worth running with a board: OTA and the link
trial, since their dialogs are the part no other test reaches. Recommended: bring those two
in as cases that need the built GUI; the others stay documented and listed (D-18).

**Unstable cases.** Issues #419, #420, #437 and #493. Recommended: one phase that finds the
causes, early, because each false red costs trust in every later comparison. No limit is
loosened without a cause. The runner counts reruns for each case from then on.

## Phase draft, for the go-ahead

One PR for each phase, prefix `T`. "Bench" says what must be connected; "you" marks where
the user is needed at the bench. D and I are difficulty and importance (1 to 10).

| Phase | Content | Depends on | D | I | Bench |
|---|---|---|---|---|---|
| T1 | Right lock in `aux_hil_bench.py` (HWT-07, #511), #437, #494; the approval rules in the bench doc, `CLAUDE.md` and skills | – | 3 | 8 | none |
| T2 | Causes of #419, #420 and #493; rerun counts | – | 6 | 6 | S3 and H723, bare |
| T3 | ST-Link: probe by chip ID, F411 flash, H723 rescue, register dump; measurements | – | 6 | 8 | both probes, H723, F411; you: wire SWD |
| T4 | Board adapter, capability markers, made-up third board, coverage ledger. No change in behavior | T2 | 7 | 9 | S3 and H723, bare |
| T5 | H723 stall, crash, watchdog, safe mode and startup images; S3 OTA pair | T4 | 6 | 10 | S3 and H723, bare, fixture LED and reset |
| T6 | Targets and groups, `list`, event stream, last passed; nightly options removed; private repository retired | T4 | 5 | 8 | S3 and H723, bare; you: the GitHub steps |
| T7 | VS Code extension: tree, run, stop, dialogs | T6 | 6 | 7 | one board |
| T8 | The other shared cases on both mains; clock 75 s; generic set | T5, T6 | 5 | 7 | S3 and H723, bare |
| T9 | Pairs in the runner: harness entries, wiring confirmation, two-board recovery; traffic cases; device verdict apart from the waveform | T3, T6 | 8 | 9 | harness A; you: wire it once |
| T10 | Selection by CI map and table (#512); evidence pruning | T8, T9 | 5 | 6 | none |
| T11 | Bench actions; fixture resets for both aux; the other aux cases | T9 | 7 | 8 | harness A with the fixture lines |
| – | `static_analysis` Q8 runs here | T8, T11 | | | harness A |
| T12 | S3 main pairs with both aux, S3 aux on SPI; the old script goes | T11 | 6 | 6 | harnesses B and C; you: rewire |
| T13 | Pin drive, UART link, GUI OTA and link trial; attended cases (K1, USB loss, power cut) | T11 | 5 | 5 | several; you |
| T14 | One fixture suite for both mains, requalified; parallel trial | T8 | 6 | 6 | S3 and H723 on the fixture |
| T15 | Fixture holds SDA and SCL, cuts the request | T11 | 6 | 6 | harness A |
| T16 | Fixture captures and decodes both buses, qualified at 10 MHz and 400 kHz | T15 | 9 | 5 | harness A |
| T17 | Injected replies, captured timing cases | T16 | 8 | 5 | harness A |
| T18 | Powered aux acceptance | T12 | 5 | 8 | motor, servo, supply; you, attended |
| T19 | H723 and F411 debugging from VS Code | T3 | 3 | 4 | probes |
| T20 | Panel: Python and vdev tests | T7 | 5 | 4 | none |
| T21 | Panel: C++ tests case by case | T20 | 6 | 4 | none |

**Order with at most three sessions**

| Wave | Sessions |
|---|---|
| 1 | T1, T2, T3 |
| 2 | T4 |
| 3 | T5, T6 |
| 4 | T7, T8, T9 |
| 5 | T10, T11, T14 |
| 6 | T12, T13, T19, then Q8 |
| 7 | T15, T18, T20 |
| 8 | T16, T21 |
| 9 | T17 |

**Bench visits.** (1) SWD wires on both STM32 boards, T3. (2) Harness A with the fixture's
reset, SDA and SCL lines all at once, T9: it serves T11, T15 to T17 and Q8. (3) S3 on the
fixture, T14. (4) Harnesses B and C, T12. (5) Motor, T18. Other bench runs need no hands.

**No coverage lost.** T4 adds a ledger: every case names the checklist IDs it proves, and an
offline test holds the set of ID and board. An ID may only disappear with a reason in the
same change. When a case moves, its old and new form both run once on the same firmware, and
the PR shows both results.

**Findings**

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
| HWT-09 | T8, T14 (fixture clock case). The 35 s windows stay (D-34) |
| HWT-10 | Not done: process starts cost 5 %, and both guards have a purpose (D-34) |
| HWT-11, 12, 29 | T8 |
| HWT-13 | T6, T9, T13 |
| HWT-14, 15 | T3, T19 |
| HWT-16 | T3 (flash), T11 (reset) |
| HWT-17 | T15 to T17; power cuts stay by hand (D-45) |
| HWT-18, 19 | T6 |
| HWT-20 | Not done: no evidence is required for a release (D-4) |
| HWT-21 | T7 |
| HWT-22 | T1, T9 |
| HWT-23 | Not done: no second fixture (D-45). The parallel trial in T14 covers bare runs |
| HWT-24 | T5 |
| HWT-25 | T6, T9, T10 |
| HWT-26 | T1, T3, T6, each with its own documents |
| HWT-27 | T13 for two GUI functions; the rest only listed (D-47) |
| HWT-28 | T1 (#437), T2 |

**Known risks**

- **Fixture pins for T16.** Decoding SPI and I2C needs six inputs; GP28, GP12/13 and GP16/17
  are free only while `hil_automation` D is not built. T16 starts with the pin plan.
- **Second ST-Link.** It was not visible to the PC. T3 works with one probe at a time if needed.
- **Extension host.** T7 first proves that it loads `.ts` files (D-41).
- **T4 changes the code that guards the bench.** Its gate is unchanged offline tests and the
  same verdicts on both boards before and after.
