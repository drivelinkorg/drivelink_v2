# DriveLink HIL pytest harness

`host/test/hil/` runs the same test suite against `drivelink-vdev` in CI and
against physical hardware on the bench (`--target vdev|bench`). Pure helpers
come from the [bench library](../bench/README.md).

## Running

```powershell
# Offline harness unit tests (CTest `host-hil-harness-unit`)
python -m pytest -c host/test/hil/pytest.ini host/test/hil/tests -v

# Against vdev (split over the CTests `host-hil-vdev-aux`, `-motor`, `-signals` and `-core`)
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
  flashes, runs a suite and restores the board.

## Options

| Option | Purpose |
|---|---|
| `--target vdev\|bench` | Select virtual device or physical bench (default `vdev`) |
| `--cli PATH` | Path to `drivelink-cli` |
| `--vdev PATH` | Path to `drivelink-vdev` (`vdev` target only) |
| `--probe-async PATH`, `--probe-link PATH` | Optional paths to `async_probe` and `link_probe` |
| `--inventory PATH` | Inventory TOML (default `bench.local.toml`) |
| `--board NAME` | Main-board inventory entry (defaults to the S3) |
| `--image normal\|bench\|hil-app\|aux-spi\|aux-i2c` | Active image on the main board (default `normal`) |
| `--firmware NAME` | ESP32-S3 image the active firmware was built on, recorded in the evidence |
| `--evidence DIR` | Directory for test evidence, `deferred.json` and `session.json` |
| `--confirm-pins` | Confirm bare-board pin driving on `--target bench` |
| `--allow-powered` | Permit `driver_supply = true` or `motor = true` (interactive TTY only) |
| `--lock-path PATH` | Absolute override of the selected board's lock, also read from `DRIVELINK_BENCH_LOCK` (S3) or `DRIVELINK_H723_BENCH_LOCK` (H723). A path that names another board's lock or `fixture.lock` is refused |
| `--ota-baseline PATH`, `--ota-candidate PATH` | The running normal image and the second image of the S3's OTA case, which defers without them. The runner builds and passes both |
| `--h723-images DIR` | The H723 recovery images (`normal.bin`, one `.bin` for each of the adapter's `recovery_images`, and `memory_map.json`); the recovery cases defer without it |

The runner's private lock and image options require the runner's live lock and
its private owner token.

## Markers and deferral

Every HIL test must carry `@pytest.mark.hil(...)`:

```python
@pytest.mark.hil(
    needs=('bare', 'ledc-pool'),
    image='normal',
    drives=('servo',),
    checklist=('S5-1-FUNCTION',),
    targets=('vdev', 'bench'),
)
```

- **`needs`.** Equipment tags of the inventory (`bare`, `fixture` …) and
  capabilities of the main board (`CAPABILITIES` in
  [`bench.boards`](../bench/README.md#board-adapters)). Any other name fails
  the collection. A case names no board: without a capability it is shared and
  runs on every main.
- **`checklist`.** What the case proves. Every case names at least one ID, and
  the [ledger](#coverage-ledger) lists them all.
- **`pool`.** Pool-only cases declare `pool=(required_count, pool_name)`, with a
  pool of the board adapter. They take their pins from its intersection with
  `harness.unconnected`.
- **Deferred.** On `--target bench`, a test whose equipment `needs`, active
  `--image`, harness `drives` roles or `--confirm-pins` approval is absent is
  recorded as **deferred** in the terminal `HIL deferred tests` summary and
  `deferred.json`, rather than silently skipped.

## Coverage ledger

[coverage.toml](coverage.toml) records what each checklist ID covers
(hw_tests/D-64). `python tools/hil.py ledger` prints which shared IDs each main
lacks.

| Table | Holds |
|---|---|
| `[cases]` | For each ID the number of cases on `vdev` and on each main |
| `[gaps.<board>]` | Shared IDs the board does not run yet, with the phase that adds them. **A gap also keeps the cases from being selected there**, so every ID of such a case needs one |
| `[retired]` | IDs, or single targets (`"ID@target"`), that are gone, each with its reason |

- **New or moved cases:** run `python tools/hil.py ledger --write` and commit the
  counts. It refuses while an ID or a target is lost without a line in `[retired]`. A
  lower count shows in the diff only: say why in the PR.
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

- `test_conformance_pinless` covers every registered type on `vdev` and all
  non-excluded pinless types on `bench`. On `vdev` a companion's required GPIOs
  (the `bus.i2c` behind `imu.i2c`) take synthetic GPIOs from the end of
  `VDEV_SYNTHETIC_GPIOS`.
- `test_conformance_gpio` covers local GPIO types on `bench`, drawing pins from
  `harness.unconnected` under the `pool` guard. It defers when any GPIO type is
  short of pins.

The tables in `_conformance.py`:

| Table | Holds |
|---|---|
| `BENCH_EXCLUSIONS` | Types skipped on a bare bench (`imu.i2c`, `link.aux` and `*.aux_*`), with reasons |
| `EXPECTED_UNREGISTERED` | Types each target doesn't register. `check_accounting()` fails on any other `UnknownType`, and on any hostable type the summary doesn't account for exactly once |
| `STAGED_OVERRIDES` | Staged values that must match another staged choice: `imu.i2c` stages model `mpu6050`, so its address is 0x68, where vdev hosts an MPU6050 |
| `ACTION_POLICY` | Every 0-arg action without a blob: `Run` (Ok plus the listed refusals) or `Skip` with a reason. An unclassified action fails before any change |

Every instance a run may add is planned before the recovery record is written,
so a killed run can be restored from that record.

## H723

- **Bare suite.** `tools/hil.py run --board h723 --suite bare` uses the same
  conformance logic under `bench-h723.lock`. It also records USB CDC pings, time
  sync at idle and under traffic, and stack and heap data.
- **Crash and watchdog cases.** `--suite bare-bench` adds the `bench` image, the
  app with BenchCrash and BenchStall. `test_core.py` runs the raw smokes of both
  boards, told by the [board adapter](../bench/README.md#board-adapters) how to
  reach the board and what its crash record holds. A smoke that is cut off leaves a
  layout recovery record.
- **Coverage.** The H723 registers the same hardware modules as the S3
  (`EXPECTED_UNREGISTERED['h723']` holds only `bus.sim`). Pinless conformance
  applies `BENCH_EXCLUSIONS` and skips GPIO module types, which
  `test_h723_pins.py` and `test_h723_fixture.py` cover.
- **Direct run.** `h723_conformance.py --port COMn` runs pinless conformance
  without pytest.
- **Recovery suite.** `--suite recovery` adds `test_h723_recovery.py`: the
  fixture resets the WeAct through its NRST and reads the loader LED to check
  installs and rollbacks interrupted by a reset, the erased-app and
  startup-fault holds, the double NRST into ROM DFU, and the watchdog and
  self-test images.
  - Its marker is `needs=('bare', 'fixture')`, and the runner passes
    `--h723-images` with image B, the startup images and the memory map.
  - The cases live in `host/test/bench/h723_recovery.py` and are tested offline
    against a fake board in `tools/tests/hil/test_h723_recovery.py`.

## Fixture suites

An inventory enables the measured checks when it declares `fixture` in
`equipment.tags` with `[fixture]` and qualified `harness.fixture_roles`, or for
the WeAct `[boards.<h723>.fixture]` and
`[boards.<h723>.harness.fixture_roles]`.

| Board | Test file | Run with |
|---|---|---|
| S3 | `test_fixture.py` (nine checks) | `tools/hil.py`, or direct `pytest --target bench --confirm-pins` |
| H723 | `test_h723_fixture.py` (nine checks) | `--board h723 --suite fixture` or `--suite nightly`, or direct pytest |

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
- The measured suites include a `SELF_QUAL` case and hard-fail missing fixture
  ports, board mismatches, or missing fixture roles on `fixture`-tagged
  inventories.
- H723 inventories need the documented signal map
  ([bench instructions](../../../docs/bench.md)) and an unconnected bare
  `dir_b`.
- Direct pytest fixture cases and the measured H723 cases (`test_h723_fixture.py`) through
  the runner require `--confirm-pins` for each approved run. The runner starts the S3
  fixture cases and the H723 recovery cases without it, but an agent asks the user first
  ([wired runs](../../../docs/bench.md#wired-runs)).
- The runner defers the H723 fixture suite without confirmation, and defers
  fixture coverage on inventories without `fixture`.
- Shared fixture changes select H723 `nightly-recovery`, which can also run the
  recovery cases in their own pytest session.
