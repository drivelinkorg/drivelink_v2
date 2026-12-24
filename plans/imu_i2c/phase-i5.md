# I5 — Retire `imu.mock`

The plan for phase I5 of [IMU I2C](roadmap.md#i5--retire-imumock), agreed on
2026-12-24. Progress, results and the handoff are in the PR description. It
implements the last part of design §8 with D-5, D-43 and D-54 to D-57.

**Goal:** the `imu.mock` type is gone from the definitions, the firmware,
vdev, the host and the tests, and its type id 114 (0x72) can't be reused.

**Wire:** the type leaves discovery and the descriptor hash changes, as D-5
approved. No core, diag or other version bump, as in I3 (D-33). A saved
layout that still holds an `imu.mock` keeps an unknown type, as for any
removed type.

**Not in scope:**
- a paused action on `fusion.mock`, or any other descriptor change (D-56);
- an MPU6050 GUI shell test (I8) and an `mpu6050` ROS check on vdev (I6);
- the user guide: three reference pages name the mock, and `/guide` updates
  them with the screenshots.

## Decisions taken in planning

- **D-54:** the generator refuses a retired type's id and name.
- **D-55:** `installed_gui_smoke.py` on a physical device uses `fusion.mock`
  and skips the calibration panel.
- **D-56:** `test_imu_mock` goes with no replacement; the bare-board smokes
  use `fusion.mock`.
- **D-57:** the bare-board checks are Part 2, run with `/bench-run`.

## Part 1 (code)

The type goes last, so every earlier step builds and tests with it present.

1. **Reserve id 114** (`tools/gen/`, `protocol/defs/registry.yaml`).
   - `registry.yaml` gets `retired_types`, a list of `{id, name}`. The
     generator checks the entries and refuses a type file that uses a
     retired id or name, and `docs/protocol/registry.md` lists them.
   - The `imu.mock` entry itself lands in step 5, with the type's removal.
   - *Tests:* `tools/gen/tests/`: a reused id, a reused name, malformed and
     duplicate entries, and the table in the docs.
2. **Native tests** (`firmware/test/native/tests/`).
   - The five mock cases of `test_imu_modules.cpp` run on the real
     `imu.i2c` over the fake bus, with their expectations kept.
   - The other users of type 114 (`test_aux_link_module`,
     `test_core_commands`, `test_core_safety`, `test_core_sources`,
     `test_configurable_loops`) use `fixture.full` for actions and
     `fusion.mock` as a sensor-loop instance.
   - *Tests:* `native`.
3. **Host and bare-board tests** (`host/test/`, `firmware/test/uart_comm/`).
   - `imu_smoke.py` loses `--modules mock`; `--modules` is required (`real`
     or `sim`). `test_imu_mock` and its `tools/hil.py` selection go.
   - `integration.py`, `smoke_core_firmware.py`, `smoke_sources_firmware.py`
     and the physical `installed_gui_smoke.py` run use `fusion.mock` on the
     sensor loop.
   - The conformance action policy, catalog and pinless list lose the type.
   - *Tests:* `hil-unit`, and `host-win` (integration, `host-hil-vdev`).
4. **GUI and ROS tests** (`host/gui/`, `host/ros/`).
   - `scenarios.py` builds its sample device with `bus.i2c` and `imu.i2c`
     (`bno055`) on vdev's simulated sensors.
   - The synthetic snapshots in `test_backend.cpp`, `test_monitor.cpp`,
     `test_panels.cpp` and the ROS `test_mapping.cpp` use `imu.i2c`.
   - The `imu.mock` panel alias goes.
   - *Tests:* `host-win` (the GUI tests and `gui-screenshots`), `ros`.
5. **Remove the type.**
   - `protocol/defs/imu.mock.yaml`, its class in `mod_mock`, and its
     registrations in `module_catalog` and vdev go.
   - `imu_mock` becomes an explicit diag source with its code retired, as
     `motor_manager` is. `registry.yaml` lists 114 as retired.
   - `tools/handbook/target_types.yaml` and `tools/agent_docs.yaml` drop it,
     and every generated output is rebuilt.
   - *Tests:* `gen`, `native`, the firmware builds and the host checks.
6. **Docs:** `docs/protocol/imu.md`, `definitions.md` (retired types),
   the READMEs that name the mock, the hardware checklist rows, and the
   HIL automation D2 note.

## Gate

The affected checks (`validate.py affected`) with zero warnings; no
`ci:full`. No new check.

## Part 2 (bench PC, `/bench-run`)

- **B0.** Main S3: `test_core` and `test_conformance` on the normal image.
- **B1.** H723: pinless conformance (`--board h723 --suite bare`).

No output pin is driven beyond the runner's standing approval. A board that
is absent then gets a hardware checklist entry naming I6's Part 2.

## Exit criteria

- No live file names `imu.mock`, apart from the retired entries that keep
  its ids, plan and decision records, logs, and the guide's own pages.
- A definition that reuses id 114 or the name `imu.mock` fails `gen.py`.
- The affected checks pass, and B0 and B1 pass or are deferred.

**Size:** about 1000 changed lines without generated files. D 4, I 5.
