# Hardware tests — Planning agenda

Working page for the design discussion. It is frozen once the design is agreed.
Answers go to [decisions.md](decisions.md); the evidence is the
[audit](README.md). Until the user gives the go-ahead there is no design or roadmap.

**To resume:** take the first topic below that isn't `decided`. Settle it, write it
down here and in `decisions.md`, commit, then start the next.

## Topics

| # | Topic | Findings | State |
|---|---|---|---|
| 1 | Approval: scope of a wiring confirmation, option bytes, what starting a task approves | HWT-22, 05 | open |
| 2 | Boundaries with `hil_automation` D and E, `aux_controller` 12, `static_analysis` Q8 and the open checks | HWT-05, 17 | open |
| 3 | One front end: how the aux cases and other bench scripts enter the runner | HWT-13, 05, 06, 07, 25 | open |
| 4 | Main-controller parity: board adapter, capabilities, which behaviors on both | HWT-01, 02, 03, 04, 24 | open |
| 5 | ST-Link: telling the probes apart, tool, uses | HWT-14, 15, 16 | open |
| 6 | Aux matrix: supported pairs, which case runs on which pair, stand-ins for hands | HWT-05, 06, 16, 17 | open |
| 7 | Selection, test depth and run time | HWT-08, 09, 10, 11, 12, 29 | open |
| 8 | VS Code tasks and presets | HWT-21, 13 | open |
| 9 | Retiring the schedule, the private repository, evidence | HWT-18, 19, 20, 25, 26 | open |
| 10 | Equipment to buy, parallel runs, GUI and ROS tests, unstable cases | HWT-17, 23, 27, 28 | open |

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
