# DriveLink HIL pytest harness

`host/test/hil/` runs the same test suite against `drivelink-vdev` in CI and
against physical hardware on the bench (`--target vdev|bench`).

## Descriptor conformance

`test_conformance.py` works through every non-builtin module type that
`drivelink-cli types` lists. `types` lists the whole `kTypeTable`;
registration only shows at `add`, which refuses an unregistered type with
`UnknownType`. For each type the suite:
- adds any `ref` companions it needs;
- checks defaults, parameter bounds and clamping, wire refusals (`ReadOnly`,
  `GpioNotAllowed`, `BadRef`), persistence across `save` + `reboot`, and
  live parameter sweeps;
- runs its 0-arg actions;
- removes the layout again.

- `test_conformance_pinless` covers every registered type on `vdev` and all
  non-excluded pinless types on `bench`. On `vdev` a companion's required
  GPIOs (the `bus.i2c` behind `imu.i2c`) take synthetic GPIOs from the end
  of `VDEV_SYNTHETIC_GPIOS`.
- `test_conformance_gpio` covers local GPIO types on `bench`, drawing pins from
  `harness.unconnected` under the `pool` guard. It defers when any GPIO type
  is short of pins.

The tables in `_conformance.py`:

| Table | Holds |
|---|---|
| `BENCH_EXCLUSIONS` | Types skipped on a bare bench (`imu.i2c`, `link.aux` and `*.aux_*`), with reasons |
| `EXPECTED_UNREGISTERED` | Types each target doesn't register. `check_accounting()` fails on any other `UnknownType`, and on any hostable type the summary doesn't account for exactly once |
| `STAGED_OVERRIDES` | Staged values that must match another staged choice: `imu.i2c` stages model `mpu6050`, so its address is 0x68, where vdev hosts an MPU6050 |
| `ACTION_POLICY` | Every 0-arg action without a blob: `Run` (Ok plus the listed refusals) or `Skip` with a reason. An unclassified action fails before any change |

Every instance a run may add is planned before the recovery record is
written, so a killed run can be restored from that record.

`tools/hil.py run --board h723 --suite bare` uses the same conformance logic
under `bench-h723.lock`. After M10 and M11 the H723 registers the same
hardware module catalog as the S3 (`EXPECTED_UNREGISTERED['h723']` holds only
`bus.sim`); pinless conformance applies `BENCH_EXCLUSIONS` and skips GPIO
module types, which `test_h723_pins.py` and `test_h723_fixture.py` cover. The
suite also records USB CDC pings, time sync at idle and under traffic, and
stack and heap data. `h723_conformance.py --port COMn` remains available for
direct pinless conformance.

`tools/hil.py run --board h723 --suite recovery` adds `test_h723_recovery.py`
(M9c): the fixture resets the WeAct through its NRST and reads the loader LED
to check installs and rollbacks interrupted by a reset, the erased-app and
startup-fault holds and the double NRST into ROM DFU. Its marker is
`needs=('bare', 'fixture')`, and the runner passes `--h723-images` with image
B, the `fault` and `hang` images and the memory map. The cases themselves
live in `host/test/bench/h723_recovery.py` and are tested offline against a
fake board in `tools/tests/hil/test_h723_recovery.py`.

## Options

| Option | Purpose |
|---|---|
| `--target vdev\|bench` | Select virtual device or physical bench (default `vdev`) |
| `--cli PATH` | Path to `drivelink-cli` |
| `--vdev PATH` | Path to `drivelink-vdev` (`vdev` target only) |
| `--probe-async PATH` | Optional path to `async_probe` |
| `--probe-link PATH` | Optional path to `link_probe` |
| `--inventory PATH` | Inventory TOML (default `bench.local.toml`; template at [bench.example.toml](../../../docs/bench.example.toml)) |
| `--board NAME` | Main-board inventory entry (defaults to the S3) |
| `--image normal\|bench\|hil-app\|aux-spi\|aux-i2c` | Active image on the main board (default `normal`) |
| `--evidence DIR` | Directory for test evidence, `deferred.json` and `session.json` |
| `--confirm-pins` | Confirm bare-board pin driving on `--target bench` |
| `--allow-powered` | Permit `driver_supply = true` or `motor = true` (interactive TTY only) |
| `--lock-path PATH` | Absolute override of the selected board's lock, also read from `DRIVELINK_BENCH_LOCK` (S3) or `DRIVELINK_H723_BENCH_LOCK` (H723). A path that names another board's lock or `fixture.lock` is refused |
| `--ota-baseline PATH`, `--ota-candidate PATH` | Firmware images for bench OTA checks |
| `--h723-images DIR` | The H723 recovery images (`normal`, `variant`, `fault`, `hang` `.bin` and `memory_map.json`); the recovery cases defer without it |

## Marker schema

Every HIL test must carry `@pytest.mark.hil(...)`:

```python
@pytest.mark.hil(
    needs=('bare',),
    image='normal',
    drives=('servo',),
    checklist=('S5-1-FUNCTION',),
    targets=('vdev', 'bench'),
)
```

Tests with `boards=('h723',)` select the pinless H723 bench. Cases without
`boards` default to the S3 on the bench. Pool-only cases declare
`pool=(required_count, eligible_gpio_tuple)`. They
take their pins from the intersection with `harness.unconnected`. The
runner's private lock and image options require the runner's live lock and
its private owner token.

On `--target bench`, a test whose equipment `needs`, active `--image`, harness
`drives` roles or `--confirm-pins` approval is absent is recorded as **deferred**
in the terminal `HIL deferred tests` summary and `deferred.json`, rather than
silently skipped.

When the inventory declares `fixture` in `equipment.tags` together with
`[fixture]` and qualified `harness.fixture_roles` (or `[boards.<h723>.fixture]`
plus `[boards.<h723>.harness.fixture_roles]` for the WeAct H723), `tools/hil.py`
(or direct `pytest --target bench --confirm-pins`) runs the nine Harness v1
checks in `test_fixture.py` on S3 or the nine M10b measured fixture checks in
`test_h723_fixture.py` on `--board h723 --suite fixture` / `--suite nightly`
(`SELF_QUAL` v4, PWM sweep, servo sweep/`stop_pwm`/`hold_park`, shared `TIM4`
motor & per-channel servo force holding, reversal, DISARM `≤ 10 ms`, watchdog
`[98, 115] ms`, 16-bit encoder rollover/invert/glitch filters including
`EncoderGlitchCapped`, and `25 kHz + 50 Hz + ≥ 60 s` cross-clock sanity).
Fixture sessions acquire the target board's lock before `fixture.lock`.
The measured suites include a `SELF_QUAL` case and hard-fail missing fixture
ports, board mismatches, or missing fixture roles on `fixture`-tagged
inventories. H723 inventories need the documented M10b signal map and an
unconnected bare `dir_b`. Direct pytest fixture cases and all runner M10b cases
require `--confirm-pins` for each approved run. The runner defers M10b without
confirmation and defers fixture coverage on inventories without `fixture`.
Shared fixture changes select H723 `nightly-recovery`, which can also run the
M9c recovery cases in their own pytest session.

## Running

```powershell
# Offline harness unit tests
python -m pytest -c host/test/hil/pytest.ini host/test/hil/tests -v

# Against vdev (also run as CTest `host-hil-vdev`)
python -m pytest -c host/test/hil/pytest.ini host/test/hil --ignore=host/test/hil/tests `
  --target vdev --cli <cli> --vdev <vdev> --probe-async <async_probe> --probe-link <link_probe>

# Against the bench board
python -m pytest -c host/test/hil/pytest.ini host/test/hil --ignore=host/test/hil/tests `
  --target bench --cli <cli> --evidence build/hil/manual-run -v
```
