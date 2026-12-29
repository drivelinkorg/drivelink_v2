# Hardware tests — Design

What gets built. Decisions are cited as `D-n` ([decisions.md](decisions.md)), findings as
`HWT-nn` ([findings.md](findings.md)), test IDs from the [inventory](test-inventory.md).
How the options were compared is in [planning.md](planning.md).

## 1. Goals

1. The same coverage of shared behavior on both mains, safety first (D-21, D-22).
2. One way to find, select and run hardware tests, for people and agents (D-17 to D-19).
3. Aux tests in that system, with a bounded number of combinations (D-28 to D-31).
4. Shorter runs without losing coverage (D-32 to D-35), and few manual steps.
5. A new main or aux controller adds data and an adapter, not copies of tests (D-7).

Not goals: a release gate (D-4), scheduled runs (D-5), new equipment (D-45), sensor and
motor emulation (D-20).

## 2. Overview

```
start       VS Code extension | terminal | agent
                     |  list --json, run --events, confirm, recover, status
runner      tools/hil.py: select, lock, confirm, build, flash, run, rerun, restore, report
                     |                       |
boards      adapter for each main      aux entry for each aux      bench actions
            (S3, H723)                 (S3, F411)                  (fixture, ST-Link, main, person)
                     |                       |
cases       host/test/hil/test_*.py: one body for each behavior, named by capability
                     |
bodies      *_smoke.py, aux_hil_bench bodies, h723_recovery.py
```

The run loop of `tools/hil.py` stays: preflight, snapshot, build, flash, pytest for each
image, one rerun, restore, recovery record. Selection, board handling and reports move to
their own modules in the phase that has to change them.

## 3. Board adapters

One class for each main kind, in `host/test/bench/`, built from code that exists in
`conftest.py`, `hil.py`, `bench_fw.py` and `CdcDevice`:

| Member | S3 | H723 |
|---|---|---|
| Endpoint, device object, reopening after a reboot | Serial port, `Device` | CDC port found again by UID, `CdcDevice` |
| Expected identity | MCU, cores, board, transport | same fields |
| Images by purpose | `normal`, `bench` (fault injection), `update-pair`, `generic` | `normal`, `bench` (the `crash` build, T5; D-65), `update-pair` (`variant`), startup images |
| Flash, recovery | Slot write | OTA, then ROM DFU; T3 adds ST-Link as the last step |
| Pins by role, pools | GPIO numbers | STM32 pin names |
| Lock, recovery record | `bench.lock` | `bench-h723.lock` |
| Capabilities | see below | see below |

**Capabilities.** A case names what it needs with `needs=`; a case that names none runs on
every main, unless the ledger has a gap for that board (D-64). Capabilities that one board
lacks today:

| Capability | S3 | H723 | Cases |
|---|---|---|---|
| `two-cores` | yes | – | Loop placement |
| `uart-rate` | yes | with the UART link | Rate trial |
| `mcpwm-pool`, `ledc-pool` | yes | – | Pin pools |
| `shared-timers` | – | yes | Timer conflicts |
| `loader` | – | yes | Install, rollback and hold cases |
| `usb-link` | – | yes | Disarm on USB loss |
| `uart-app` | yes | – | The UART transport app |
| `image-variants` | yes | – | Generic image |

A board's limits (stack floor, tolerances, timer width) are data of its adapter, each with
its reason. No case file compares a board kind. An offline test registers a made-up third
board and checks that every shared case is selected for it (D-21). Code: `bench/boards.py`.

**Raw smokes.** The scripts in `firmware/test/uart_comm/` take the endpoint and the expected
identity from the adapter in place of a fixed baud and `assert (mcu,…)==(1,…)`. T5 adds opening
the USB port again after a reboot (D-66).

## 4. Names

**Target:** `s3`, `h723`, a pair with its bus (`h723+f411:spi`), or `all` for every connected
board. **Group:**

| Group | Holds | Today |
|---|---|---|
| `core` | Protocol, layout, storage, identity, conformance, capture, test generator, stacks, placement | S3-01 to 03, 06 to 08, 16 to 19, 27; H7-01, 03, 04 |
| `safety` | Arm, disarm, timeouts, stall, watchdog, crash record, safe mode | S3-04, 09, 23 to 26; BX-09 |
| `outputs` | Motor, encoder and servo paths, timers, pin drive | S3-10 to 13; H7-05, 06; BX-02 |
| `buses` | Absent IMU, aux bus without a peer | S3-14, 15; BX-01 |
| `clock` | Clock model, command sources and link timing | S3-05, 21; H7-02 |
| `link` | Rate trial, UART app, H723 UART link | S3-20, 28; BX-06 |
| `update` | OTA with confirm and rollback | S3-22; the H723's OTA |
| `recovery` | Interrupted installs, holds, rollback, startup images | H7-R1 to R7 |
| `measured` | Outputs measured by the fixture | S3-F1 to F9, H7-F1 to F9 |
| `aux` | Main and aux pairs, the F411's ROM DFU flash | AX-01 to 20, BX-03, 04, 10 |
| `gui` | GUI OTA and link trial on a board | part of GU-01 |
| `everything` | All of the above that the connected boards and the wiring allow | – |

The old suite names go without aliases (D-19). **Depth:** `--long` uses 180 s clock runs.
Capture, test generator, mock motor and the UART app are full-only (D-22, D-34, D-81): a run of named
groups lists them as not run. They run in `everything`, by name, or when their code changed.
The generic S3 image runs a chosen set (D-82).

**Attended cases** (D-18) carry `attended=True`. Every run lists them as "needs a person" and
starts them only with `--attended`, also when they are named: `--ids`, `--failed`, `--changed`,
`everything` and the panel's "Run All" never start them alone (D-49). In the panel, running one
attended case opens a dialog first, and its yes sets `--attended`. Powered cases also need
`--allow-powered` and a yes for that run.

## 5. Command and data contract

| Command | Does |
|---|---|
| `hil.py list [--json]` | Every case and target: group, wiring, attended, typical time, last verdict with commit and distance to `HEAD`. Also GUI, Pi and robot checks with their command |
| `hil.py run TARGET GROUP`, `--ids FILE`, `--changed [BASE]`, `--failed` | Starts a run |
| `run --events` | One JSON object for each line on stdout |
| `hil.py confirm HARNESS [--by-agent]`, `--withdraw` | Wiring confirmation |
| `status`, `recover`, `review`, `log`, `lock`, `unlock` | As now; `recover` finds the pending run itself |
| `hil.py prune` | Lists old raw folders, deletes after a yes (D-44) |

**Events:** `plan` (boards, cases, expected time), `question` (id, kind, text, choices),
`phase` (build, flash …), `case-start`, `case-result` (verdict, time, message, file and line,
evidence), `run-end`. Answers come as lines on stdin. The stream carries a version number.
The runner, not the client, decides what needs a question.

**Who may answer.** Questions about attended steps and power are answered only at a terminal
(stdin is a TTY) or in a dialog of the extension, which names itself when it starts the run
(D-49). A run started by an agent or by another client refuses these cases before anything
is flashed. The name is no protection against a client that lies; it stops accidents.

**Stop.** A stop line, Ctrl+C or a closed stdin ends the running case, restores the board and
then ends the run. Killing the runner itself still leaves the recovery record, as now.

**Report.** One schema for all runs, with start, end and wait times for each case and
question. Typical times come from the last passing reports.

## 6. Wiring confirmation

- The inventory gains `[harness.<name>]` entries: `wired`, and the lines of each board. The cases that they
  allow follow from the lines (D-87, D-90). The present `aux_roles`, `motor_roles` and `fixture_roles` move there.
  One entry holds both mains on the fixture (D-88).
- `confirm` stores harness, digest of its declared wiring, time, and who entered it, beside
  the locks. It ends after 12 hours, with another digest, or by `--withdraw` (D-11). A run that
  has started isn't cut off by the 12 hours; a withdrawal stops it before its next wired session (D-90).
- **One harness at a time** (D-48): `confirm` withdraws every other confirmation that shares a
  board or the fixture, and the question names them.
- **Unwired cases on wired pins** (D-53): the inventory refuses a case that drives pins as
  unconnected when a pin belongs to a harness that is declared as wired, on both mains.
- **Recovery** (D-52) needs no valid confirmation for the USB routes. Before it uses the
  fixture's reset line without one, it asks.
- Each wired run checks it under the lock and copies it into the report. The fixture harness
  follows the same rule on both mains (D-12).
- Where the question appears: a dialog in VS Code, a prompt in a terminal; an agent asks in
  chat and uses `--by-agent` (D-40). Without an answer, wired cases are reported as not run.
- A powered inventory (`motor` or `driver_supply`) never uses a stored confirmation: those
  cases stay attended (D-9, D-49). Today the runner refuses such a bench for every run and for
  `recover`; T12 adds the powered path with its own restore and recovery.

## 7. Pairs

- A pair run holds the main's lock, then the aux's lock, then `fixture.lock`; the order is
  fixed. Preflight, snapshot and recovery cover both boards.
- An aux entry gives kind, console, flash route, images for each bus and rate, pins by role,
  and capabilities (`aux-bootloader`, `aux-dfu`).
- **What a case exercises** decides where it runs (D-29):

| `exercises` | Cases | Runs for |
|---|---|---|
| `pair` | `steady`, `hello`, disarmed `closed-loop` | each supported pair and bus |
| `aux` | `reset`, `watchdog`, `link-loss`, `reject`, `peer`, `pair` (two aux), `boot`, `hold`, `update`, `recover`, hang image | each aux and bus, with one main |
| `main-bus` | `sda-held`, `sda-release`, `scl-held`, `i2c-abort`, `request-cut` | each main and bus, with one aux; the S3 main in T12 |

- The bodies in `aux_hil_bench.py` stay. pytest cases call them; `main`, its report, its
  recovery file and its constants for ports and device IDs go (D-17).
- S3 × F411 runs the `pair` cases only (D-30).
- **Verdict.** Device checks decide. A waveform that was not captured is listed as "not
  measured", never as passed; its open check stays.

**Harnesses** (D-28)

| Name | Wires |
|---|---|
| A, standing | H723 with the F411 on SPI and I2C, the S3 aux on the same I2C bus, the fixture |
| B | H723 with the S3 aux on SPI |
| C | S3 main with the S3 aux or the F411 |

## 8. Bench actions

A case asks for an effect; the inventory names the provider; the report records it.

| Action | Provider, best first |
|---|---|
| `flash_aux`, `erase_aux_record` | ST-Link (F411), esptool (S3), person with ROM DFU |
| `reset_aux`, `hold_aux_reset` | Fixture line, person. Not SWD: the F411 bootloader treats an NRST pulse (`PINRSTF` alone) differently (aux_controller/D-26) |
| `hold_line` (SDA, SCL), `cut_request` | Person until T15, then the fixture. Releasing SDA inside a clear attempt (at most nine pulses in 1 ms) is triggered by SCL in the fixture's firmware: a USB command can't be timed for it |
| `read_level` | A pin of the main that is wired to the line, person with a meter |
| `power_cycle` | Person (D-45) |
| `press` (K1, BOOT0) | Person; for the F411's ROM recovery the main's `boot0` wire |

A provider must be shown once to do the same as the hand it replaces: the case runs with
both, and the PR shows both reports.

## 9. ST-Link

- One module in `host/test/bench/`, taken from `Stm32SwdReader`. It uses
  `STM32_Programmer_CLI`, `index=` to go through the probes, and hot-plug for reads.
- **Before any write** it reads the 96-bit UID (H723 `0x1FF1E800`, F411 `0x1FFF7A10`; `vendor/`
  headers) twice and compares it with the inventory's `device_id`. No match: refused (D-27).
- **Refused always:** option bytes, read protection, mass erase (D-13). While the
  inventory declares a motor or driver supply, every connection needs the user's yes, reads
  too: core registers can only be read from a halted core (D-3, D-51).
- **Uses** (D-24): F411 bootloader, app and record; H723 rescue as the last step of `recover`;
  a dump of PC, fault registers, reset flags and crash record when a board stops answering.
- After a rescue the H723's update records are brought in line by the same rule as after DFU.
- Verdicts of watchdog, stall and timing cases never come from a halted core.
- **Locks.** Looking for a probe by chip ID touches every board with SWD wires, so the search
  holds the locks of all of them, and is refused when one is taken. The locks of the other
  boards are then released. The connection that writes reads the ID again first.

## 10. VS Code extension

- In `.vscode/extensions/drivelink-tests/`, TypeScript run as it is (D-41). VS Code accepts
  unpacked workspace extensions since 1.89
  ([notes](https://code.visualstudio.com/updates/v1_89)); the user accepts it once.
- It uses the [Testing API](https://code.visualstudio.com/api/extension-guides/testing): a tree
  target, group, case, with the cases on the S3's `generic` image in a node of their own (D-93); run
  profiles "Run" and, once `--long` exists (T8), "Run long"; buttons for changed, failed and everything; tags for
  wired and attended.
- It holds no test rule. It starts `hil.py` through `tools/devenv.py`, shows events, answers
  questions with dialogs. The runner sends a question before unwired runs that are expected to
  take more than 5 minutes (D-39).
- No dependency at run time. CI checks types, tests it against a recorded event stream, and runs it in a
  real VS Code with a fake runner (D-92).
- Later, other tests join as further sources (D-42): Python through unittest and pytest
  collection, C++ through the case lists of doctest and Qt Test.

## 11. Selection by changed paths

1. **Board:** the path map in `tools/validation/checks.py`: a path that enters `fw-s3`,
   `fw-h723`, `aux-f411`, `aux-s3`, `fw-s3-hil-app` or `fixture` concerns that board.
2. **Cases:** one table of code areas, for all boards, names the cases of each area by their ledger IDs,
   with its portable and its platform paths apart (D-79). Each main that a firmware path concerns also runs its
   startup case. An unknown path in a board's build selects all unwired cases of that board. A changed test file
   selects the cases that use it, found from the imports and script names in the source. Paths that differ between the S3
   images repeat the selected cases marked `generic` on that image (D-82). [The README](../../tools/hilrun/README.md#code-areas) has the keys.
3. **Shared code:** `host/cli/`, `host/libdrivelink/`, `host/test/bench/`, the harness files in
   `host/test/hil/`, `tools/hil.py`, `tools/bench_fw.py` and what they import
   enter no firmware build. They concern every board and select a short set of cases (D-78).
4. **Report:** the selection by area, wired cases that would apply but have no confirmation, checks that are run by
   hand, and paths that no hardware test covers.

Checked against the old rules over the last 50 merged PRs (D-35).

## 12. Fixture

| Step | Adds | Pins |
|---|---|---|
| T9a | The pin plan for all steps below, before anything is wired | – |
| T11 | A reset target for the F411 beside the S3 aux's (`GP20`) | `GP28`, locked from T9a on (D-89) |
| T15 | Hold SDA or SCL, open-drain through 330 Ω; release on SCL edges; cut the request line | `GP12`, `GP13`; `GP17` for a switch in the request line |
| T17 | Edges of one bus line, CS or SCL, as the start of the cutoff time | `GP16` (CS) or `GP13` (SCL); the aux's PWM, DIR and servo on `GP6` to `GP8`, in place of the S3 main's |

The [pin plan](phase-t9a.md#the-pin-plan) (D-86) shares `GP16` and `GP17` with the UART endpoint of `hil_automation` phase D,
and `GP6` to `GP8` with the S3 main: neither is wired together with T17. Each change of the fixture protocol is agreed with the user.

## 13. Coverage ledger

Every case names the checklist IDs it proves. `host/test/hil/coverage.toml` lists each ID with its
targets and the number of cases on each. An offline test fails when an ID or a target disappears
without a line in the `retired` list with its reason. Its gaps are the shared IDs that a main
lacks: they are the parity table, and they keep those cases from being selected (D-64).

When a case moves, old and new form run once on the same firmware, and the PR shows both.

## 14. Adding a controller

| Main | Aux |
|---|---|
| Inventory entry and lock name | Inventory entry and lock name |
| Adapter: endpoint, images, flash, recovery, limits, capabilities | Entry: console, flash route, images, pins, capabilities |
| Path map entry (comes with its CI build) | same |
| Cases for what only this board has | same |
| Fixture channel map, if it is measured | Reset line, if hands are to be avoided |

The shared cases then run without a change. The ledger names what is missing.

## 15. What stays manual

Powered motor and servo tests, power cuts, K1 as a user feature, analog waveforms, sensors
that must be moved, Pi, robot and most GUI checks, and wiring itself.

## 16. Open points

| Point | Settled in |
|---|---|
| Both ST-Links together: the second was not visible to the PC on 2026-12-27 | T3 |
| SWD speed and error rate; what a halt does to the watchdog with each tool | T3 |
| Which shared S3 cases need other limits on the H723. Known: [phase-t8.md](phase-t8.md), step 2 | T5, T8 |
| Whether parallel runs disturb timing cases (D-37) | T14 |
| Free pins for the H723's bus cases beside harness A (D-53): settled by D-80 | T8 |
