# DriveLink HIL pytest harness

`host/test/hil/` runs the same test suite against `drivelink-vdev` in CI and
against physical hardware on the bench (`--target vdev|bench`). Pure helpers
come from the [bench library](../bench/README.md).

## Running

```powershell
# Offline harness unit tests (CTest `host-hil-harness-unit`)
python -m pytest -c host/test/hil/pytest.ini host/test/hil/tests -v

# Against vdev (split over the CTests `host-hil-vdev-aux`, `-motor`, `-signals` and `-core`; with
# `--vdev-board h723` the CTests `host-hil-vdev-h723` and `-h723-motor`)
python -m pytest -c host/test/hil/pytest.ini host/test/hil --ignore=host/test/hil/tests `
  --target vdev --cli <cli> --vdev <vdev> --probe-async <async_probe> --probe-link <link_probe>

# Against the bench board
python -m pytest -c host/test/hil/pytest.ini host/test/hil --ignore=host/test/hil/tests `
  --target bench --cli <cli> --evidence build/hil/manual-run -v
```

- **Inventory.** For a physical run, copy
  [bench.example.toml](../../../docs/bench.example.toml) to `bench.local.toml`
  at the repository root (gitignored).
- **Lock.** `build/hil/bench.lock` prevents concurrent access to the S3; see
  [Inventory and locks](../bench/README.md#inventory-and-locks).
- **Unattended runs** go through `python tools/hil.py run`, which builds,
  flashes, runs the cases of the named [groups](#groups) and restores the board.

## Options

| Option | Purpose |
|---|---|
| `--target vdev\|bench` | Select virtual device or physical bench (default `vdev`) |
| `--cli PATH` | Path to `drivelink-cli` |
| `--vdev PATH` | Path to `drivelink-vdev` (`vdev` target only) |
| `--vdev-board esp32s3\|h723` | The main whose profile, adapter and documented pins vdev has ([cases on vdev](#cases-on-vdev)). Default `esp32s3` |
| `--probe-async PATH`, `--probe-link PATH` | Optional paths to `async_probe` and `link_probe` |
| `--inventory PATH` | Inventory TOML (default `bench.local.toml`) |
| `--board NAME` | Main-board inventory entry (defaults to the S3) |
| `--image normal\|bench\|hil-app` | Active image on the main board (default `normal`) |
| `--firmware NAME` | ESP32-S3 image the active firmware was built on, recorded in the evidence |
| `--evidence DIR` | Directory for test evidence, `deferred.json` and `session.json` |
| `--allow-powered` | Permit `driver_supply = true` or `motor = true` (interactive TTY only) |
| `--lock-path PATH` | Absolute override of the selected board's lock, also read from `DRIVELINK_BENCH_LOCK` (S3) or `DRIVELINK_H723_BENCH_LOCK` (H723). A path that names another board's lock or `fixture.lock` is refused |
| `--ota-baseline PATH`, `--ota-candidate PATH` | The running normal image and the second image of the OTA case, which defers without them. The runner builds and passes both |
| `--h723-images DIR` | The H723 recovery images (`normal.bin`, one `.bin` for each of the adapter's `recovery_images`, and `memory_map.json`); the recovery cases defer without it |

The runner's private options for its lock, image, wiring confirmation (`--confirmation`) and aux (`--pair`) require its live lock and
its private owner token. `--runner-events` and `--attended` are the runner's too: it follows the
session and passes a person's answers through them. Without them, attended cases are deferred.

## Groups

`tools/hil.py run TARGET GROUP...` starts the cases of a group. TARGET is `s3`, `h723`, a main of the
inventory, a [pair](../../../docs/bench.md#runs-of-a-main-with-an-aux), or `all` for each that is connected. The [commands](../../../docs/development.md#automated-bench-runs)
and the rules for [wired runs](../../../docs/bench.md#wired-runs) are in the docs.

| Group | Holds |
|---|---|
| `core` | Protocol, layout, storage, identity, conformance, capture, test generator, stacks and placement |
| `safety` | Arm, disarm, timeouts, stall, watchdog, crash record and safe mode |
| `outputs` | Motor, encoder and servo paths, timers and pin drive |
| `buses` | Absent IMU, and an aux bus without a peer |
| `clock` | Clock model, command sources and link timing |
| `link` | Rate trial and the UART transport app |
| `update` | OTA with confirm and rollback |
| `recovery` | Interrupted installs, holds, rollback and startup images, through the fixture |
| `measured` | Outputs measured by the fixture |
| `aux` | Main and aux controller together, on a pair: `hil.py run h723+f411:spi aux` |
| `everything` | Every group with its [full-only cases](#markers-and-deferral), and the cases marked `generic` on the S3's generic image too |

### What exists and when it last ran

`python tools/hil.py list` prints the groups of both mains with their number of cases, usual time and last
pass, and what stays outside the runner ([other_checks.toml](other_checks.toml)). `list TARGET GROUP...` prints
the cases, with IDs that `run --ids FILE` takes. It needs no board, lock or CLI.

- **Full-only cases** run in `everything` and not in their group, which counts them apart: its other numbers, its
  time and its last pass leave them out. `everything` counts them in.
- **Last pass:** of a group, the oldest last pass of its cases, so all of them have passed since. A `+` after
  the commit marks a run with uncommitted changes.
- **Usual time:** the median of a case's last ten passes, without the time that a person took. A run's time
  adds what the runner needs for each case and image.
- **`list --json`** holds the same for other programs. `version` changes when a reader would break. Each case has
  its `file`, from the repository root, and the `line` where it begins, its decorators included.
  [list.json](../../../tools/tests/hil/list.json) is a recorded list of made-up cases, those of the recorded
  [event stream](#event-stream) among them. A test keeps it current.

## Event stream

`run --events` is for a program that shows a run, such as the VS Code extension. It writes one JSON object for
each line on stdout and nothing else there. Everything else that prints goes to stderr, or comes as a `note`.
Without `--events` a terminal shows the same events as text.

Every object has `v` (1, changed when a reader would break), `event` and `time` (UTC).

| Event | Fields |
|---|---|
| `plan` | `boards` (`target`, `kind`, `name`, `port`); `cases` (`id`, `group`, `wired`, `attended`, `reasons` why it won't run, `expected_s` or null); `expected_s` of the whole run, and `untimed`, the cases without a known time |
| `question` | `id`, `kind` (`wiring`, `long-run`, `attended`), `text`, `choices`, `case` or null, `harness` or null |
| `question-closed` | `id`, `choice` and `by`; both null when the run stopped first |
| `phase` | `target`, `phase` (`preflight`, `build`, `flash`, `test`, `rerun`, `restore`), `image` or null, `text` |
| `case-start` | `case`, `attempt` (2 for the rerun of a failure) |
| `case-result` | `case`, `attempt`, `verdict` (`pass`, `fail`, `error`, `deferred`, `stopped`), `final` (false for a first failure, which is rerun unless the run ends before that), `started`, `ended`, `duration_s` without `waiting_s`, `message`, `file` and `line` of a failure, `evidence` (paths) |
| `note`, `error` | `text` |
| `run-end` | For each board: `target`, `verdict`, `report` (path), `restored` (null when the run never touched the board), `stopped` (null, or `reason`, `phase`, `image`, `case`, `time`) |
| `end` | `code`, the exit code. Always the last event. Wrong arguments give none: they end the command with a message on stderr and exit code 2 |

A case ID is `TARGET NODE@IMAGE`. The start of a stream, shortened:

```json
{"v": 1, "event": "plan", "time": "2027-01-15T08:00:00.000+00:00", "boards": [{"target": "s3", "kind": "esp32s3", "name": "main", "port": "COM3"}], "cases": [{"id": "s3 test_capture.py::test_capture@normal", "group": "core", "wired": false, "attended": false, "reasons": [], "expected_s": 240}], "expected_s": 302, "untimed": 0}
{"v": 1, "event": "question", "time": "2027-01-15T08:00:01.000+00:00", "id": 1, "kind": "long-run", "text": "This run takes about 5 min. Start it?", "choices": ["start", "skip"], "case": null, "harness": null}
```

[events.jsonl](../../../tools/tests/hil/events.jsonl) is the recorded stream of a whole run against a fake
bench, with each kind of question, a rerun and a case that didn't run. A test keeps it current.

**Answers and the stop** go to stdin, one JSON object for each line:

```json
{"answer": 1, "choice": "start"}
{"stop": true}
```

- **A closed stdin is a stop,** so a client that dies ends its run. Without `--events`, stdin is read only for
  the questions.
- **A line that is neither** gives an `error` event and changes nothing. So does an answer to a question that
  isn't open, or that isn't one of its choices.
- **A client that stops reading** holds nothing up: the run goes on, and a stop still works.
- **A stop** interrupts the running case, whose fixtures restore the layout, and starts no other. During a build
  or a flash it takes effect when that step has ended. A restore is never cut short. A case that hasn't ended
  30 s later is killed, and the restore repairs the layout from the case's record. The H723's recovery cases
  get two minutes, since their cleanup installs the normal image again. The run ends with the verdict
  `stopped` and exit code 2, unless a case failed before. The case that was cut off is `stopped` too, and
  counts neither as a run nor as a failure.
- **A crash, a time limit or Ctrl+C** closes the running case (`error`, or `stopped` after Ctrl+C) and an open
  question too.
- **`wiring`** comes before the plan, once for each harness whose wired cases would start and which isn't
  [confirmed](../../../docs/bench.md#wiring-confirmation). Only a terminal and `--client vscode` get it. `confirm` stores the
  user's yes for 12 hours, `skip` starts the other cases. `harness` holds what a dialog shows: `harness` (its name),
  `boards`, `fixture` (whether it uses it), `lines` (`board`, `pin`, `role`, `to`), `withdraws` (the harnesses whose
  confirmation a yes takes back), `hours` and `digest`. `hil.py confirm [NAME] --json` gives the same as `question`, with the
  state of each harness, and stores nothing.
- **`long-run`** comes before an unwired run that is expected to take more than five minutes (hw_tests/D-39). A
  case without a known time counts for ten seconds.

## Attended cases

A case with `attended=True` needs a person at the bench. No selection starts it: not its group, `--ids`,
`--failed`, `--changed` or `everything`. It is reported as "needs a person" until a run has `--attended`
(hw_tests/D-49).

- **Who may start one:** a person at a terminal, or the VS Code extension, which names itself with
  `--events --client vscode` and shows the questions as dialogs. Any other `--attended` is refused before
  anything happens. An agent asks the user to run it.
- **In the case,** the fixture `person` asks: `person.ask('Is the LED on?', ('yes', 'no'))` returns the choice.
  Without choices, the only one is `done`.
- The time a person takes is in the report as `waiting_s`. It counts neither as the case's time nor towards the
  session's time limit.

## Markers and deferral

Every HIL test must carry `@pytest.mark.hil(...)`:

```python
@pytest.mark.hil(
    group='outputs',
    needs=('bare', 'ledc-pool'),
    image='normal',
    drives=('servo',),
    checklist=('S5-1-FUNCTION',),
    targets=('vdev', 'bench'),
)
```

- **`group`.** What the case is for, one of the [groups](#groups) in `bench/groups.py`
  (hw_tests/D-19). Required.
- **`attended`.** `True` for a case that needs a person at the bench ([attended cases](#attended-cases)).
  Default `False`.
- **`full_only`.** `True` for a long mock or transport case that a run of its group leaves out
  (hw_tests/D-81). It is listed as "only in everything", and an image that only such cases need is not
  built. `everything`, `--ids`, `--failed` and `--changed` run it. Never for a safety case.
- **`generic`.** `True` for an unwired case of the normal image that also runs on the S3's generic image, by
  `everything`, `--generic` and `--changed` (hw_tests/D-82).
- **`every_vdev`.** `True` for a vdev case that also runs on vdev as the other mains ([cases on vdev](#cases-on-vdev)).
- **`needs`.** Equipment tags of the inventory (`bare`, `fixture` …) and
  capabilities of the main board (`CAPABILITIES` in
  [`bench.boards`](../bench/README.md#board-adapters)). Any other name fails
  the collection. A case names no board: without a capability it is shared and
  runs on every main.
- **`auxes`.** The auxes that a case of the group `aux` runs with, such as `('f411',)`. It runs on each pair with one of
  them and never on a main alone. The fixture `aux` reads the aux's boot line and resets it.
- **`checklist`.** What the case proves. Every case names at least one ID, and
  the [ledger](#coverage-ledger) lists them all.
- **`pool`.** Pool-only cases declare `pool=(required_count, pool_name)`, with a
  pool of the board adapter. They take their pins from its intersection with
  `harness.unconnected`.
- **Pins.** Cases drive only pins that the inventory declares unconnected and that no wired harness
  uses, through the runner and in direct pytest. It needs no option.
- **Deferred.** On `--target bench`, a test whose equipment `needs`, active
  `--image`, `drives` roles or [wiring confirmation](../../../docs/bench.md#wiring-confirmation) is absent is
  recorded as **deferred** in the terminal `HIL deferred tests` summary and
  `deferred.json`, rather than silently skipped.

## Cases on vdev

A case for both targets has one body. On vdev only the endpoint and what is plugged in differ (simulation/D-64). The
loop rates are the board's, because vdev's clock waits for its loops (simulation/D-35).

- **Board.** `--vdev-board` gives `bench.board` the adapter of that main, so `needs` chooses the cases as on the bench.
  Without the option every vdev case runs as the S3; as another main only those marked `every_vdev`: the ones whose
  behavior depends on the board.
- **Pins and pools** are those of the [documented harness](../bench/README.md) (`bench.documented`).
- **`bare`** unplugs the simulated motors and SPI auxes for a case that expects a bare board, and does nothing on the bench.
- **`scenario`** sends a [scenario action](../../vdev/README.md#scenario-controls) to the suite's vdev.
- **The H723's vdev** runs on its UART link. Over its USB link it would disarm when a CLI call ends, since a closed
  connection is a pulled cable there (simulation/D-60).

`test_model_parity.py` holds the models against the boards (simulation/D-68): the SPI clock, the longest glitch filter and the
error of an absent sensor, with the same expected values on vdev and on the bare boards. The values follow from the
drivers' rules. Where a board disagrees, the board is right: correct the model and the case.

## Coverage ledger

[coverage.toml](coverage.toml) records what each checklist ID covers
(hw_tests/D-64). `python tools/hil.py ledger` prints which shared IDs each main
lacks.

| Table | Holds |
|---|---|
| `[cases]` | For each ID the number of cases on `vdev`, on each main and on each pair |
| `[gaps.<board>]` | Shared IDs the board does not run yet, with the phase that adds them. **A gap also keeps the cases from being selected there**, so every ID of such a case needs one |
| `[retired]` | IDs, or single targets (`"ID@target"`), that are gone, each with its reason |

- **New or moved cases:** run `python tools/hil.py ledger --write` and commit the
  counts. It refuses while an ID or a target is lost without a line in `[retired]`. A
  lower count shows in the diff only: say why in the PR.
- **A new or renamed ID** also joins the [code areas](../../../tools/hilrun/README.md#code-areas) it checks.
  `--changed` finds its case through them, and a test fails for an ID in none.
- **A skipped case** (`@pytest.mark.skip`) proves nothing and doesn't count.
- **A board gets a shared case:** delete its gap, then write the counts.
- `tests/test_markers_unit.py` compares the ledger with the collected cases. With a made-up
  third main it checks that every shared case reaches a new board, and it refuses the name of a
  board in a shared case file.

## Descriptor conformance

`test_conformance.py` works through every non-builtin module type that
`drivelink-cli types` lists. `types` lists the whole `kTypeTable`; registration
only shows at `add`, which refuses an unregistered type with `UnknownType`. For
each type the suite:

- adds any `ref` companions it needs;
- checks defaults, parameter bounds and clamping, wire refusals (`ReadOnly`,
  `GpioNotAllowed`, `BadRef`), persistence across `save` + `reboot`, and live
  parameter sweeps;
- runs its 0-arg actions;
- removes the layout again.

Two tests share it:

- `test_conformance_pinless` covers every registered type on `vdev`, as either main, and all
  non-excluded pinless types on `bench`. On `vdev` a type and its companions take pins and units
  as the GPIO test below does.
- `test_conformance_gpio` covers local GPIO types on `bench`, drawing pins from
  `harness.unconnected` under the `pool` guard. The board adapter picks the pins and
  units of each type: on the H723 a timer or bus unit serves only some pins. The case
  defers, and names the type, when the pins don't serve every GPIO type.

The tables in `_conformance.py`:

| Table | Holds |
|---|---|
| `BENCH_EXCLUSIONS` | Types skipped on a bare bench (`imu.i2c`, `link.aux` and `*.aux_*`), with reasons |
| `EXPECTED_UNREGISTERED` | Types each target doesn't register. `check_accounting()` fails on any other `UnknownType`, and on any hostable type the summary doesn't account for exactly once |
| `VARIANTS` | Types that run more than once, with other staged values: `imu.i2c` as `mpu6050` at 0x68 and as `bno055` at 0x28, where vdev has them. Each names the action of the other model and the refusal it must get |
| `ACTION_POLICY` | Every 0-arg action without a blob: `Run` (Ok plus the listed refusals) or `Skip` with a reason. An unclassified action fails before any change |

Every instance a run may add is planned before the recovery record is written,
so a killed run can be restored from that record.

## H723

- **Unwired cases.** `tools/hil.py run h723 core clock outputs` uses the same
  conformance logic under `bench-h723.lock`. It also records USB CDC pings, time
  sync at idle and under traffic, and stack and heap data.
- **Crash and watchdog cases.** The group `safety` runs most of its cases on the `bench` image, the
  app with BenchCrash and BenchStall. `test_core.py` runs the raw smokes of both
  boards, told by the [board adapter](../bench/README.md#board-adapters) how to
  reach the board and what its crash record holds. A smoke that is cut off leaves a
  layout recovery record. The protocol, core, safety and source smokes also run on
  vdev, over TCP and without the BenchCrash (simulation/D-88).
- **Coverage.** The H723 registers the same hardware modules as the S3
  (`EXPECTED_UNREGISTERED['h723']` holds only `bus.sim`). Pinless conformance
  applies `BENCH_EXCLUSIONS`, and the GPIO conformance runs on the declared
  unconnected pins. The bare pin, servo, bus and IMU cases are the S3's, on the roles in
  `[boards.<h723>.harness.roles]`. `test_h723_pins.py` adds outputs that share a timer.
- **Recovery cases.** `run h723 recovery` runs `test_h723_recovery.py`: the
  fixture resets the WeAct through its NRST and reads the loader LED to check
  installs and rollbacks interrupted by a reset, the erased-app and
  startup-fault holds, the double NRST into ROM DFU, and the watchdog and
  self-test images.
  - Its marker is `needs=('bare', 'fixture')`, and the runner passes
    `--h723-images` with image B, the startup images and the memory map.
  - The cases live in `host/test/bench/h723_recovery.py` and are tested offline
    against a fake board in `tools/tests/hil/test_h723_recovery.py`.

## Measured cases

An inventory enables the measured checks of a main when a wired harness gives it `fixture_roles` (and the WeAct
`reset_target` and `led`), beside a `[fixture]` with its board identity. The tag `fixture` follows from that.

| Board | Test file | Run with |
|---|---|---|
| S3 | `test_fixture.py` (nine checks) | `tools/hil.py run s3 measured`, or direct `pytest --target bench` |
| H723 | `test_h723_fixture.py` (nine checks) | `tools/hil.py run h723 measured`, or direct pytest |

Both files measure through `_fixture_checks.py`: a `Board` names the pins,
timers, Pico capture channels and protocol port, and the test cases keep the
tolerances and verdicts that differ. `tests/test_fixture_checks_unit.py` runs
the measurements on a simulated board and Pico.

They cover:

- `SELF_QUAL` v4;
- the PWM sweep, and the servo sweep with `stop_pwm` and `hold_park`;
- on the H723, force holding on a shared `TIM4` motor and per servo channel;
  on the S3, recovery from a loop stall;
- reversal, DISARM within 10 ms and the watchdog at 98 to 115 ms;
- 16-bit encoder rollover, invert and glitch filters, including
  `EncoderGlitchCapped`;
- cross-clock sanity at 25 kHz and 50 Hz over at least 60 s.

Rules:

- Fixture sessions acquire the target board's lock before `fixture.lock`.
- The measured cases include a `SELF_QUAL` case and hard-fail missing fixture
  ports, board mismatches, or missing fixture roles on `fixture`-tagged
  inventories.
- H723 inventories need the documented signal map
  ([bench instructions](../../../docs/bench.md)) and an unconnected bare
  `dir_b`.
- Every wired case needs a valid [wiring confirmation](../../../docs/bench.md#wiring-confirmation) of its harness, through
  the runner and in direct pytest. Without it, and on inventories without `fixture`, these cases are
  reported as not run.
- A change to the shared fixture code selects `measured` on both mains, and `recovery` on the H723,
  whose cases run in a pytest session of their own.
