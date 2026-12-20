# I2 — `imu.i2c` in place, with a model setting

The plan for phase I2 of [IMU I2C](roadmap.md#i2--imui2c-in-place-with-a-model-setting),
agreed on 2026-12-20. Progress, results and the handoff are in the PR
description. It implements design §2 (identity, `model`, address), §3 (the
I2 layout) and §9 (the panel) with D-3, D-20, D-26, D-27, D-28, D-29 and
D-30.

**Goal:** type 48 becomes `imu.i2c` with a `model` param whose only value is
`bno055`. The component becomes `mod_imu_i2c` with a per-model interface and
the BNO055 as its one implementation. The BNO055's behaviour, its native
test expectations and every existing item id stay the same.

**Wire change (approved, D-3, D-28, D-30):** the type name, the `model`
param, the widened `address` range, the `retired: true` entries and the
diagnostic source name. Only the descriptor hash changes: no
`protocol_version` or `VERSION` bump. `ci:full` on the PR.

**Not in scope:**
- the `mpu6050` model value, its items, `WrongModel`, `InitFailed` stages 5
  and 6, and the ROS change (I3);
- any change to the BNO055 driver's register logic, its calibration codec or
  `modeAvailability`;
- vdev registering `bus.i2c` or `imu.i2c` (I4), and retiring `imu.mock` (I5);
- the user guide pages that name `imu.bno055` (`guide/src/content/`, the
  diagrams). They wait for `/guide` (docs/agent-workflow.md, Hard rules);
  only the regenerated `guide/src/data/generated.json` is committed here.

## Part 1 (cloud)

Needs nothing from the user's PC. Set up with `sh tools/setup_linux.sh base`,
`arm`, `host` and `dup` (as root where it says). ESP-IDF v5.5.2 is optional:
if it can't be installed, `fw-s3` is left to CI. Read the `CLAUDE.md` files
on the path of every file you edit: `protocol/CLAUDE.md`,
`firmware/CLAUDE.md`, `firmware/components/CLAUDE.md`, `host/CLAUDE.md`,
`host/gui/CLAUDE.md`.

1. **Definitions.** `git mv protocol/defs/imu.bno055.yaml
   protocol/defs/imu.i2c.yaml`, then:
   - `type: imu.i2c`, `type_id: 48` and `realtime: forbidden` unchanged.
   - `model` param, id 102: `type: enum`, `values: {bno055: 0}`,
     `default: bno055`, `flags: [reboot_required]`, with a description
     ("Sensor model. Selects the driver and which items apply.").
   - `address` (id 3): `min: 40`, `max: 105` (0x28–0x69), default 40, with a
     description saying `start()` accepts only the model's addresses
     (BNO055: 0x28, 0x29; MPU6050 from I3: 0x68, 0x69) (D-28).
   - Replace the comment above id 3 with `retired: true` entries for ids 1
     `sda_pin`, 2 `scl_pin`, 4 `bus_hz`, 5 `timeout_ms` and 7 `unit` (the
     names they had before the move to `bus.i2c`, at commit `5ab2d16a`).
   - Descriptions name the model they apply to: `startup_mode`, the
     `calibration.*` offset and SIC params (ids 64–85), the BNO055-only
     signals (Euler, quaternion, linear accel, gravity, mag,
     `calibration_status.*`, `actual_mode`) and the four actions say
     "BNO055 only."; the divisors, `accel.*`, `gyro.*`, `temperature`,
     `valid`, `sample_age_us`, `sample_count` and `available` say nothing
     about the model. Keep each description short.
   - `protocol/defs/diag_codes.yaml`: the `imu_bno055` source entries
     become `imu_i2c` (the source is resolved from the type's YAML
     namespace and type id). `InitFailed` arg0 reads "stage: 2 bus
     reference, address claim, or an address the model doesn't accept; 3
     BNO055 identity and config; 4 BNO055 calibration restore; core stages
     0x100 through 0x103 retain their meaning".
   - Run `python tools/gen/gen.py` and commit what it regenerates:
     `type_imu_i2c.hpp` (the old `type_imu_bno055.hpp` goes),
     `types.hpp`, `diag_codes.hpp`, `registry.hpp` (the hash),
     `docs/protocol/types/imu.i2c.md`, `docs/protocol/diag-codes.md`,
     `docs/protocol/registry.md`, `host/data/planning.json` and
     `guide/src/data/generated.json`. Never hand-edit them.
   - Fix every link to `types/imu.bno055.md`.
   - The Python HIL reference (`firmware/test/uart_comm/protocol.py`) names
     no type: check with grep and say so in the PR.
   - Tests: `python tools/validate.py --only gen` (the generator tests
     cover retired entries and enums already; add one only if a case is
     missing). `protocol/test/test_pin_needs.cpp` moves to
     `defs::imu_i2c`.

2. **Firmware component `mod_imu_i2c` (D-27).** `git mv
   firmware/components/mod_imu_bno055 firmware/components/mod_imu_i2c`, so
   history follows. The layout:
   - `include/mod_imu_i2c/model.hpp`: the per-model interface. One abstract
     class `Model` with no allocation in its calls:
     - `sampleBytes()`: the per-tick read budget for `attachRegisters`;
     - `addressValid(uint8_t)`: the model's addresses;
     - `init(uint32_t &stage)`: the start sequence's init callable,
       reporting the model's stage (BNO055: 3 or 4);
     - `readSample(Sample &)`, `mode`/availability for the published
       `available` bits;
     - `runAction(id, in, out)` for the model's actions;
     - a factory `Model *makeModel(uint8_t model, mod_bus::RegisterDevice &,
       State &)` used once in `start()` (setup allocation is allowed;
       `nullptr` for an unknown value).
   - The shared parts stay in the module: the bus client, `SampleStatus`,
     `AxisDivisors` and the temperature divisor, publishing and
     `ReadFailed` (D-7, D-26). `sample_status.hpp`, `divisors.hpp` and
     `sample_status.cpp` move with the component, namespace `mod_imu_i2c`.
   - BNO055 code goes to `include/mod_imu_i2c/bno055/` and `src/bno055/`
     (`driver`, `state` with the calibration codec and `modeAvailability`,
     and the model class), namespace `mod_imu_i2c::bno055`. Its register
     logic is moved, not rewritten.
   - `module.cpp` binds `model` (id 102), and in `start()`:
     1. builds the model from `model`; an unknown value fails stage 2
        (`ctx.fail(2, -1, model)`; it can't happen from the descriptor, so
        this is a programming guard);
     2. checks `addressValid(address)`, else `ctx.fail(2, -1, address)`
        before any bus access (D-28);
     3. then the I1 sequence (`resolveI2cRegisters`,
        `startRegisterClient` with the model's `sampleBytes` and `init`),
        with the same stages and arguments as today.
     The tick and `runAction` dispatch to the model; their behaviour is
     unchanged for the BNO055.
   - Remove `mod_imu_bno055/bus.hpp` and the `Bus` alias; the driver and
     `fake_imu_bus` use `mod_bus::RegisterDevice` (I1 note, D-26).
   - `kType` is `mod_imu_i2c::kType`.
   - Build lists: `mod_imu_i2c/CMakeLists.txt` (IDF component name and
     native target `drivelink_mod_imu_i2c`), `firmware/components/native.cmake`,
     `firmware/targets/esp32s3/main/CMakeLists.txt` and `main.cpp`,
     `firmware/targets/stm32h723/CMakeLists.txt` (sources and include) and
     `src/core_config.cpp`, `mod_mock/CMakeLists.txt`,
     `host/vdev/CMakeLists.txt`, `firmware/test/native/CMakeLists.txt`,
     and the comments in `bus_master_idf/CMakeLists.txt` and
     `mod_bus/src/bus_i2c.cpp`.
   - `imu.mock` (`mod_mock/src/modules.cpp`) uses
     `mod_imu_i2c::bno055::State` and the shared `SampleStatus`; its
     behaviour is unchanged.
   - Tests:
     - `test_imu_modules.cpp`, `fake_imu_bus.hpp/.cpp`,
       `test_imu_sample.cpp`, `test_core_layout.cpp`: only the renames
       (includes, namespaces, `defs::imu_i2c`, `RegisterDevice`, the
       type name in a test title). No expectation changes; check with
       `git diff -M origin/main --word-diff` that only identifiers moved,
       and say so in the PR (workflow Extra rules).
     - New cases in `test_imu_modules.cpp` (or a new
       `test_imu_i2c_model.cpp`): `model` defaults to `bno055`; an address
       of 0x68 with model `bno055` fails `InitFailed` stage 2 with arg1
       0x68 and touches no bus (no attach, no transfer); 0x29 still starts;
       the descriptor carries the retired ids with no slots.
   - README: `mod_imu_i2c/README.md` (the model interface, the file
     table, how I3 adds a model) replaces the BNO055 README; update
     `firmware/components/CLAUDE.md`, `firmware/README.md`,
     `mod_bus/README.md`, `mod_mock/README.md`,
     `firmware/targets/stm32h723/README.md`,
     `module_adapters_idf/README.md` and `stm32/bus_master/README.md`
     where they name the old component or type.

3. **Host tools and tests.**
   - `tools/hil.py`: the affected-path row becomes
     `firmware/components/mod_imu_i2c/`;
     `tools/tests/hil/test_runner.py` follows.
   - `tools/validation/checks.py` and
     `tools/tests/validate_tests/test_affected.py`: the component path.
   - `host/test/hil/_conformance.py`: `MODULE_CATALOG`,
     `EXPECTED_UNREGISTERED['vdev']`, `BENCH_EXCLUSIONS` and the
     `calibration_apply` skip use `imu.i2c`; the README table and
     `host/test/hil/tests/test_conformance_unit.py` follow.
   - `host/test/aux_bus_bench.py` (and `test_aux_bus_bench.py`): the type
     name and messages.
   - `host/test/imu_smoke.py` uses type id 48, not the name: update its
     comments and messages only if they name the type.
   - `host/gui/tests/test_backend.cpp`: the test descriptor name.
   - Tests: `python tools/validate.py --only hil-unit`.

4. **GUI panel (D-20, D-29).** `git mv host/gui/modules/imu.bno055
   host/gui/modules/imu.i2c`, then:
   - `CMakeLists.txt`, `register.cpp` and the QML import URI
     (`DriveLink.Modules.ImuBno055` becomes `DriveLink.Modules.ImuI2c`);
     `imu.mock/Panel.qml` imports `../imu.i2c`.
   - **Model-aware:** a pure function in `calibration.hpp` decides the
     panel's content from the type name and the instance's running
     `model` value, read from the generic params surface
     (`backend.params`, the row named `model`; a missing row, as on
     `imu.mock`, means `bno055`). For `bno055` the panel is as today; for
     any other value it shows a short note ("Calibration for this model
     is not in this panel yet; use Params and Actions.") and sends
     nothing. The panel adds no backend, wire or safety rule
     (`host/gui/CLAUDE.md`, custom panels).
   - **Calibration file (D-29):** export writes `"type": "imu.i2c"` and
     `"model": "bno055"`, version 1. Import accepts `"type": "imu.i2c"`
     with model `bno055` (or no `model`) and a legacy `"type":
     "imu.bno055"` file as model `bno055`; any other type or model is
     refused as today ("The file is for …; this instance is …").
     `imu.mock` keeps refusing `imu.i2c` files and the reverse, as today.
   - Tests (`host/gui/tests/test_panels.cpp`, `gui-panels`): the
     resource path; the model decision (`bno055`, missing, another
     value); export writes `imu.i2c` and the model; import of a legacy
     `imu.bno055` file is accepted for an `imu.i2c` target; the
     existing refusals with the new type names.
   - The panel README, `host/gui/README.md`, `host/gui/design.md` and
     `host/README.md` where they name the type.

5. **Docs, plans and duplication.**
   - `docs/protocol/imu.md`: the type is `imu.i2c` with `model`; the
     BNO055 sections say they apply to model `bno055`; the address rule;
     the diagnostic source; a short "Models" section (one value now,
     `mpu6050` in I3).
   - `docs/bench.md`, `plans/hardware-checklist.md` rows that name the
     type for checks still to run (past log rows in
     `plans/hardware-log.md` stay as they are).
   - `host/vdev/README.md`: "vdev does not register `imu.i2c`".
   - The HIL automation D2 note already names `imu.i2c`; check its
     roadmap section still holds and edit it only if this PR changes
     what it assumes.
   - `python tools/dup.py update` after the moves (the baseline names
     `mod_imu_bno055/src/module.cpp`); never edit the baseline by hand.
     A new copy the gate flags (the model interface or the moved panel)
     is shared or accepted with a reason.
   - If the code ends up differing from design §2/§3/§9 or D-27 to D-30,
     update them here. Notes for I3 go in its roadmap section.

## Gate

- `ci:full` (wire change; workflow Gate).
- Local, before pushing: `python tools/validate.py affected` (expected:
  `gen`, `native`, `hil-unit`, `dup`, `host-linux` with `gui-panels`,
  `agent`, `fw-h723`, and `fw-s3` when ESP-IDF is installed, else left to
  CI). Name what ran and what is left to CI in the PR.
- No size or `max_run_us` record (workflow Gate: I3, I6, I7).

## Part 2 (bench PC, `/bench-run`)

Firmware on the device changes (the type name, `model`, the address
check), so the bare-board IMU checks run on both targets (workflow Gate).
The runner uses its standing approval for declared-unconnected pins; the
direct `aux_bus_bench.py` run asks first.

- **B0, ESP32-S3:** flash the branch's normal image, then `python
  tools/hil.py run --affected origin/main`. It must include
  `test_imu.py::test_imu_missing_sensor` (now type `imu.i2c`, model
  `bno055`: `InitFailed` stage 2 or 3, ARM refused), `test_imu_mock` and
  `test_conformance.py` (pinless and GPIO, with `imu.i2c` excluded on the
  bench); add them with `--only` if the selection leaves one out. Check
  with `drivelink-cli types` and `items 48` that the device reports
  `imu.i2c` with `model` and the retired ids absent.
- **B1, STM32H723:** `python tools/hil.py run --board h723 --affected
  origin/main` with the H723's conformance cases, then, with the user's
  approval, the H723 bare IMU case of `python host/test/aux_bus_bench.py
  --main h723 --confirm-bare-board --report <path>` (`imu.i2c` with no
  sensor: `InitFailed`, ARM refused).
- The real BNO055 checks stay deferred (#136, #153, workflow Bench).
- A saved layout with a BNO055 instance from `main` survives the OTA to
  this branch with its calibration params (type id and item ids kept,
  D-3): check on the S3 if it has one saved; otherwise note it as not
  run.
- Log each run in `plans/hardware-log.md`; the numbers go in the PR.

## Exit criteria

- The device reports type 48 as `imu.i2c` with `model` (default `bno055`)
  and `address` 40–105; ids 1, 2, 4, 5 and 7 are retired; every other id
  is unchanged; the generated files are current.
- No `mod_imu_bno055`, `imu.bno055` or `imu_bno055` left outside the user
  guide pages, frozen plans and handoffs, the hardware log and the
  calibration file's legacy import path.
- The BNO055 native tests pass with only renames; the new model and
  address tests pass.
- The panel loads for `imu.i2c` and `imu.mock`, is model-aware, and
  imports legacy `imu.bno055` files.
- The selected CI jobs (`ci:full`) pass, B0 and B1 pass, and the PR is
  ready for review.

**Size:** about 1100–1500 changed lines, mostly renames. **Ratings:** D 5,
I 7.
