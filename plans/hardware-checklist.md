# Hardware checklist

Run these checks as the equipment becomes available. [Bench instructions](../docs/bench.md) cover ports, wiring and recovery. The [development guide](../docs/development.md) covers builds and guarded bench firmware. Use host tools and firmware with matching protocol versions. Use a fresh PowerShell session for each GUI command block so bench settings carry over only when you set them.

- Record each run in the [hardware log](hardware-log.md) with the build, setup and check IDs. Cite one result for multiple IDs where it meets each criterion. Retire checks after they pass and their results are logged.
- Add future deferred checks here with the command, equipment, verification and pass criteria. Dry-run the same script against vdev or the bare board with mock modules.
- Before each powered motor procedure, put the wheels off the ground, use a current-limited supply and a low duty cap, and keep a hand on the power switch. For floor bring-up, lower the wheels at the script's prompt after verifying polarity. Restore layouts, settings and normal firmware as each procedure requires.
- [HIL automation](hil_automation/status.md) is automating the checks that need no powered motor. As each one becomes automated, its entry gets an `Automated by:` line.
- Follow the [Pi setup](https://drivelinkorg.github.io/drivelink_v2/pi/prepare/) and [ROS 2 setup](https://drivelinkorg.github.io/drivelink_v2/ros/install/) for released packages. Correct the guide if a physical run exposes a difference.

## HIL Phase A1 bare-board regression

On 2026-12-08, the bare-board CLI, capture, test generator, identity,
mock motor and clock checks passed on COM3. The loop placement protocol
checks also passed. The original disarmed loops-only layout and settings
were verified after every run. A subsequent COM4 capture found at least
1,600 B free in each of the eight baseline tasks. Stack observations
with the two temporary affinity loops remain deferred because COM3 timed
out during the COM4 follow-up. See the [hardware log](hardware-log.md).

On 2026-12-08 (Phase A2), `pytest host/test/hil --target bench` passed all
13 bare normal-image tests on COM3 without `--confirm-pins` and reported 32
tests deferred (pin-driving checks awaiting approval, `bench` and `hil-app`
image checks, COM4 `console`-tag bench affinity check, and OTA binary checks).

Run the scripts from `host/test/` with `--cli <cli>`, using
`--endpoint serial://COM3` unless noted. Verify the original layout and
settings after each run and log the script's PASS output.

| Deferred check | Equipment and pass criteria |
|---|---|
| `loop_affinity_smoke --stacks` | Working DriveLink connection. Every required task, including the two temporary loops, has more than 1 KiB free. |
| `imu_smoke --modules real --missing-sensor --sda 8 --scl 9` | User approval and GPIO 8/9 disconnected. InitFailed appears and ARM is refused. |
| `aux_bus_bench --confirm-bare-board` and `aux_hil_bench --case bare --confirm-bare-board --out <new-directory>` | User approval and GPIO 4–5 and 10–15 disconnected. Both buses detect and clear overload, LinkDown alone blocks ARM, and `cli task-stats` confirms required stack headroom. Use the [aux bare-board procedure](../docs/bench.md#auxiliary-controller-phase-7). |
| `ota_smoke --baseline <baseline> --candidate <candidate>` | User approval, matching baseline and distinct candidate images, and the F9 partition table. Confirmation, rollback, NVS preservation and original firmware restoration pass. Use the [OTA procedure](../host/README.md#ota). |

## Phase A3 automated criteria

| ID | Criterion | Automated by |
|---|---|---|
| HIL-AFFINITY | Unloaded loop placement, persistence and restoration | `test_loop_affinity.py::test_loop_affinity` |
| HIL-STACK-NORMAL | Link stack marks on normal firmware during loop placement | `test_loop_affinity.py::test_loop_affinity_link` |
| HIL-STACK-BENCH | Link stack marks and effective affinity on bench firmware | `test_loop_affinity.py::test_loop_affinity_bench` |
| HIL-MOTOR-FUNCTION | Unloaded PWM and encoder firmware behavior | `test_motor.py::test_motor_real_no_motor` |
| HIL-MOTOR-POOL | Unloaded actuator and encoder pool exhaustion | `test_motor.py::test_motor_pool` |
| S5-1-FUNCTION | Unloaded servo firmware behavior | `test_servo.py::test_servo_real_no_servo` |
| S5-1-POOL | Unloaded servo channel and timer pool exhaustion | `test_servo.py::test_servo_pool` |
| HIL-AUX-BARE | Bare aux bus overload and ARM interlock | `test_aux.py::test_aux_bus_bench` |
| HIL-CORE-SMOKE | Device discovery, benign diagnostics and normal-image bench refusal | `test_core.py::test_hardware_smoke` |
| HIL-PROTOCOL | Production UART framing and protocol reply contracts | `test_core.py::test_smoke_protocol_firmware` |
| HIL-CORE-LAYOUT | Mock layout, reboot persistence and cleanup | `test_core.py::test_smoke_core_firmware` |
| HIL-SAFE-MODE | Bench safe-mode entry and persisted layout recovery | `test_core.py::test_smoke_core_safe_mode` |
| HIL-SAFETY | Mock arm, mailbox, watchdog and disarm behaviors | `test_core.py::test_smoke_safety_firmware` |
| HIL-SAFETY-BENCH | Bench crash behavior and recovery with mock outputs | `test_core.py::test_smoke_safety_bench` |
| HIL-WATCHDOG | Bench watchdog panic and reboot recovery | `test_core.py::test_smoke_safety_wdt` |
| HIL-SOURCES | Source references and binding validation with mock modules | `test_core.py::test_smoke_sources_firmware` |
| HIL-CAPTURE-MOCK | Mock capture trigger and readback | `test_capture.py::test_capture_mock` |
| HIL-TESTGEN-MOCK | Mock test generator command and signal behavior | `test_testgen.py::test_testgen_mock` |
| HIL-CLOCK | Device clock fit and held-out timing residual | `test_time.py::test_time_sync` |
| HIL-IDENTITY | Device identity and saved name restore | `test_identity.py::test_identity` |
| HIL-LINK-RATE | UART baud trial and restoration on the existing pins | `test_link.py::test_link_rate_trial` |
| HIL-MOTOR-MOCK | Mock motor control, watchdog and layout round trip | `test_motor.py::test_motor_mock` |
| HIL-MOTOR-STALL | Bench mock-motor stall and watchdog recovery | `test_motor.py::test_motor_mock_stall` |
| HIL-OTA | Explicit production OTA baseline, rollback and restoration | `test_ota.py::test_ota_bench` |
| HIL-IMU-MISSING | Missing-sensor behavior on unloaded I2C | `test_imu.py::test_imu_missing_sensor` |
| HIL-UART-APP | All 22 standalone UART HIL app cases | `test_uart_comm.py` |
| HIL-CONFORMANCE | Pinless descriptor-driven conformance across non-GPIO hostable module types | `test_conformance.py::test_conformance_pinless` |
| HIL-CONFORMANCE-GPIO | Unconnected-pin descriptor-driven conformance across local GPIO module types | `test_conformance.py::test_conformance_gpio` |

## Phase C2b automated criteria

Verified on qualified Harness v1 (`test_fixture.py`, `fixture` and `nightly` suites; see the [hardware log](hardware-log.md)).

| ID | Criterion | Automated by |
|---|---|---|
| C2B-PICO | RP2350 `SELF_QUAL` v2 (1 kHz/20 kHz/100 kHz/50 Hz PWM and 1 kHz/50 kHz quad handoffs, `clk_sys`, `0` underruns) | `test_fixture.py::test_fixture_self_qualification` |
| C2B-PWM | S3-to-Pico `actuator.pwm_dir` `5/20/100 kHz` × `±0.25/0.5/0.75` duty (`±0.2%` freq, `±0.5%` duty, `DIR` level) | `test_fixture.py::test_fixture_pwm` |
| S5-2 | S3-to-Pico `actuator.servo_pwm` `50/100/333 Hz` × `1000/1500/2000 µs` (`±0.2%` freq, `±1.0 µs` width), `stop_pwm` idle low, and `hold_park` | `test_fixture.py::test_fixture_servo` |
| C2B-REVERSAL | S3 `5 kHz` PWM/DIR signed reversal rule (nonzero PWM stopped cleanly before `DIR` toggles) | `test_fixture.py::test_fixture_reversal` |
| C2B-DISARM | Explicit `DISARM` stops active S3 PWM low within `≤ 10 ms` (observed past `≥ 200 ms`) | `test_fixture.py::test_fixture_disarm` |
| C2B-WATCHDOG | `100 ms` command watchdog drops S3 PWM low within `98–115 ms` (observed past `≥ 200 ms`, `Watchdog` disarm reason) | `test_fixture.py::test_fixture_watchdog` |
| C2B-ENCODER | Pico-to-S3 `feedback.quadrature` exact counts (`±70,000` at `100 kHz`, `100,000` at `500 kHz` across DMA handoffs, `invert`, `1000/10000 ns` glitch filters) | `test_fixture.py::test_fixture_encoder` |
| C2B-CROSS-CLOCK | Independent S3-to-Pico `25 kHz` PWM + `50 Hz` servo comparison and `≥ 60 s` host `GET_CLOCK` sanity (`±0.5%`) | `test_fixture.py::test_fixture_cross_clock` |
| C2B-RESET | Single open-drain `EN` reset pulse (`GP18`) recovers intentional `bench-stall` with normal/bench layout intact | `test_fixture.py::test_fixture_stall_recovery` |

**A3 gate passed during B1.** On 8–9 December 2026 IST, COM3 and COM4
enumerated on the verified unloaded board, and the user approved the GPIO
campaign. Runs `20261208-181011-81c041f` and `20261208-182853-81c041f`
each passed 27 cases in the first attempt. Only the explicit-image OTA
case deferred. The COM4 minima from both runs seed the normal and bench
references. Raising the normal `diag` reference by 1,024 B tripped the
256 B regression check in `20261208-184449-81c041f`. The standalone UART
HIL app passed all 22 cases in `20261208-184727-81c041f`. Each run verified
normal firmware, the saved layout, disarm, and bench-command refusal. See
the [hardware log](hardware-log.md).

**B1 scheduled qualification pending.** The installed Windows service verified
the busy skip with the shared lock held. The live dispatch passed 49 tests and
verified normal restoration, the private artifact, and the public PR comment.
Before closing B1, log three consecutive qualifying 04:17 IST scheduled runs.
Each needs the required tests, including all 22 UART HIL cases, valid evidence,
COM4 stack captures and verified normal restoration. Named GPIO pool and
explicit OTA image deferrals are allowed. See the [B1 gate](hil_automation/phase-b1.md#gate).

**A4 gate passed.** On 2026-12-08, after the #208 review fixes,
`python tools/hil.py run --suite bare --only test_conformance` passed on COM3
from a clean tree (`1cdbd446ff38`, `normal` image `0.3.2+g04187c9`, run
`20261208-112614-04187c9`, `dirty: false`, verified by `hil.py review`) with
zero reruns against an unloaded board (`unconnected = [39, 40, 41, 42, 47]`):
- `HIL-CONFORMANCE` verified all 5 non-excluded pinless types:
  `controller.cascade_pid`, `actuator.mock`, `feedback.mock`, `imu.mock` and
  `fusion.mock`.
- `HIL-CONFORMANCE-GPIO` verified all 5 local GPIO types:
  `actuator.pwm_dir`, `feedback.quadrature`, `actuator.servo_pwm`, `bus.spi`
  and `bus.i2c`. None was short of pins.
- `check_accounting()` held: 6 peer/sensor types in `BENCH_EXCLUSIONS`, and
  `bus.sim` the only unregistered type, as `EXPECTED_UNREGISTERED` lists.
- Every action outcome matched `ACTION_POLICY`.
- `hil.py` verified the normal image, the saved 1000/100 Hz loops-only
  layout, the disarmed state and the `bench-crash` refusal after cleanup.

The earlier run `20261208-100353-c2fb205` passed the same cases but ran a
dirty tree. Both are in the [hardware log](hardware-log.md).

The physical gate also settles these review questions (2026-12-08), each only
checkable on the board:

- The guarded flash's esptool session: settled on 2026-12-08 during
  `hil.py recover 20261208-095728-c2fb205` after fixing `SlotFlash.program` in
  `tools/bench_fw.py` to set `loader.sync_stub_detected = True` on the already
  running `esptool` stub; `recovery-flash.log` verified stub reuse (`Stub is
  already running. No upload is necessary.`), the `460800` baud change, flash
  verification, the RTS hard reset, and port close before normal verification.
- An interrupted app write followed by a reset: whether the bootloader falls
  back to the other slot, and that `hil.py recover` then refuses and the manual
  procedure in [bench.md](../docs/bench.md#hil-runner-and-recovery) restores the board.
- The UART HIL app on COM3 passed its readiness check and all 22 tests on
  the first attempt during B1 (`20261208-184727-81c041f`).
- `smoke_safety_firmware.py --bench --wdt` finished inside the harness's
  120 s timeout during both B1 qualification passes.
- An interrupt during a layout-changing test: whether the 20 s grace before the
  hard kill lets the layout restore finish, or the runner's layout repair does.

## Motor, encoder and scope

Use one wiring setup for the base motor tests, sweep, capture and GUI checks. The CLI smoke scripts restore their temporary layouts. For the GUI checks, stage the equivalent real actuator, encoder and controller layout once and select the mode each check requires.

### Default motor smoke and deliberate stall (F5a-1 / F5a-2 / F5b)

- **Run.** `python host/test/motor_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --confirm-first-run --pwm-pin P --dir-pin D --enc-a A --enc-b B --cpr C [--gear G] [--duty-cap 0.2] [gains/targets/tolerances]`, normal firmware (25 kHz PWM, 1000 ns filter). Run that baseline once, then the same with `--stall` on a `CONFIG_CORE_BENCH_CRASH=y` build (flash the normal firmware afterwards). Both passed on the bare board with `--no-motor` (`--pool-check` on the normal build)
- **Needs.** Motor driver, motor and encoder
- **Verify.** Follow the first-run procedure. Check encoder polarity in open loop before entering closed loop, then verify velocity and position tracking, watchdog force and longest tick. The `--stall` run stalls the control loop for 2 s in velocity mode.
- **Pass.** Polarity is positive, tracking is within the specified tolerances and the normal run has zero overruns. The watchdog trip sets `forced` and zero applied duty, and the encoder moves at most 2 counts in 0.5 s. The stall raises Fault/LoopStalled and the encoder moves at most 25% of its free run at the pre-stall speed. After the stall, `forced` is set and duty is zero. The stall counts toward overruns.

- **Deferred after #321.** Rerun the powered motor form above in the next F5
  motor/encoder session. The controller must accept a fresh velocity command.
  From 5 s after that, position change over at least 1 s of host monotonic time
  must give averages that stay within `--velocity-tolerance` of
  `--velocity-target` (default 2 ± 0.5 rad/s) for 1 s. The position must stay
  within `--position-tolerance` of its target (default 0.15 rad) for 1 s.
  The watchdog and restoration criteria above still apply.

### PWM and encoder filter sweep (Runtime settings 3)

- **Run.** Use the default motor smoke command above with `--pwm-freq F --glitch-ns N` on normal firmware. Cover F 5000, 20000 and 100000 Hz within the driver's rating, and N 0, 1000 and 10000 ns. Each sweep run covers the F5 motor-path criteria at those settings. Then, with the motor supply off and a scope on PWM and DIR, use the same real pin arguments with `--loop-rate 2000 --pwm-freq 5000 --no-motor` for reversal, and separately with `--no-motor --freq-check`. These workflows passed on the bare board using the chip's own frequency counter.
- **Automated by.** Digital unloaded pin checks (PWM frequencies/duties, `DIR` reversal rule, `DISARM`/watchdog cutoff, and `0/1000/10000 ns` encoder filter checks without motor supply/driver) are covered by `test_fixture.py::test_fixture_pwm`, `test_fixture_reversal`, `test_fixture_disarm`, `test_fixture_watchdog`, and `test_fixture_encoder` (`C2B-PWM`, `C2B-REVERSAL`, `C2B-DISARM`, `C2B-WATCHDOG`, `C2B-ENCODER`). Powered motor/driver/encoder tracking stays open here.
- **Needs.** Motor driver, motor, encoder and scope.
- **Verify.** Follow the first-run procedure and use each sweep run for F5 motor-path coverage at those settings. Measure PWM frequency and duty at the pin, and observe DIR against the PWM pulses on a reversal.
- **Pass.** Tracking and stop meet the default motor smoke criteria at every tested frequency and at filter settings 0 and 1000 ns. At 10000 ns the encoder loses no counts while edges stay over 10 µs apart. Measured frequency is within 1% of the requested value and DIR never changes during a PWM pulse on a reversal.

### Test generator and capture (F7b)

- **Run.** `python host/test/testgen_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --confirm-first-run --pwm-pin P --dir-pin D --enc-a A --enc-b B --cpr C [--gear G --duty-cap 0.2 --probe-duty 0.1 --min-response R] --loop-rate 1000` (normal firmware). Same workflow passed with mocks on vdev and bare board
- **Needs.** Motor driver, motor and encoder
- **Verify.** Follow the first-run procedure. Check for a positive step before the chirp, capture the generated input and response at 1 kHz, and verify STOP, hold, fresh-command handoff and watchdog cancellation.
- **Pass.** The positive response exceeds the supplied minimum. The step and chirp stay bounded, with regular capture and zero overruns. A fresh command takes over after STOP. The original layout and settings are restored.

### GUI manual commands (H2d-2)

- **Run.** In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `open_loop`. Set the minimum response `R` for the motor. The dry run passed on vdev with a mock actuator (`112:0:512` input, `112:0:256` response, minimum 0.5).

   ```powershell
   $env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COM3'
   $env:DRIVELINK_GUI_BENCH_INPUT = '32:0:514'
   $env:DRIVELINK_GUI_BENCH_VALUE = '0.1'
   $env:DRIVELINK_GUI_BENCH_RESPONSE = '32:0:257'
   $env:DRIVELINK_GUI_BENCH_MIN_RESPONSE = 'R'
   & '<path to gui_monitor_tests.exe>' benchCommand
   ```

- **Needs.** Motor driver, motor and encoder
- **Verify.** Follow the first-run procedure. Send `duty_sp` through the GUI value group and read it back over a Monitor subscription. Exercise the ramp to zero on release, Latch past the watchdog, Hold all and DISARM. In the GUI, manually drag and release, use Latch and press Esc while dragging.
- **Pass.** Readback equals the sent value and velocity magnitude reaches at least R while commanded. The input is zero after release and after Hold all. The device stays armed after 0.5 s latched and is disarmed at the end. In manual checks, release ramps to rest and Esc stops the motor immediately.

### GUI Tune and auto re-run (H2e-1 / H2e-2)

- **Run.** In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `velocity` with working gains. Set the step `S` and minimum response `R` for the motor. Dry runs passed on vdev, including the gain-change path, and on the bare board with `DRIVELINK_GUI_BENCH_STAGE_MOCK=1` for H2e-1.

   ```powershell
   $env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COM3'
   $env:DRIVELINK_GUI_BENCH_TUNE = '32:0'
   $env:DRIVELINK_GUI_BENCH_TARGET = '32:0:512'
   $env:DRIVELINK_GUI_BENCH_RESPONSE = '32:0:257'
   $env:DRIVELINK_GUI_BENCH_STEP = 'S'
   $env:DRIVELINK_GUI_BENCH_MIN_RESPONSE = 'R'
   $env:DRIVELINK_GUI_BENCH_GAIN = '32:0:32'
   & '<path to gui_tune_tests.exe>' benchTune
   ```

- **Needs.** Motor driver, motor and encoder
- **Verify.** Follow the first-run procedure. Run a Tune step on `velocity_sp` through capture configuration, arm, START, TestgenDone and readback. Check metrics, return to zero and Stop mid-run. For H2e-2, raise `vel.kp` by 10% to trigger an auto re-run, then return it to its original value during a 3 s run to cancel and re-run. Stop and disarm. In the GUI, manually try a gain drag between runs, F5, Stop, Esc mid-run, a slider drag mid-run with Auto re-run enabled, A/B and Restore.
- **Pass.** A completed run has post-trigger samples, regular timing, response magnitude of at least R and a rise-time metric. `velocity_sp` reads zero after each run and after cancellation. Stop gives a stopped run. Auto re-run completes with the new gain, the canceled run is discarded, and `vel.kp` returns to its original value. The device finishes disarmed. In manual checks, Esc stops the motor immediately and marks the run with DISARM, while a gain drag stops the motor before the re-run.

### GUI plant identification (H2e-3)

- **Run.** In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `velocity` with working gains. The test commands `duty_sp` during the step. Set the minimum gain `K` for the motor. Optional settings are `DRIVELINK_GUI_BENCH_FROM`, `DRIVELINK_GUI_BENCH_DURATION` and `DRIVELINK_GUI_BENCH_APPLY=0`. A dry run passed on vdev.

   ```powershell
   $env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COM3'
   $env:DRIVELINK_GUI_BENCH_IDENTIFY = '32:0'
   $env:DRIVELINK_GUI_BENCH_TO = '0.2'
   $env:DRIVELINK_GUI_BENCH_MIN_GAIN = 'K'
   & '<path to gui_tune_tests.exe>' benchIdentify
   ```

- **Needs.** Motor driver, motor and encoder
- **Verify.** Follow the first-run procedure. Exercise the GUI's plant identification path, including the switch to `open_loop`, mode restoration, the return to zero and the FOPDT velocity fit. Apply the suggested gains and restore the originals. Stop another run mid-step and disarm. Manually check the tab, confirmation, Esc during a step and the speed choice.
- **Pass.** The mode reads `velocity` after each step and after Stop, and `duty_sp` reads zero. The gain K is positive and meets the specified minimum. The fit is usable, T and L are plausible for the motor, and timing is regular. The device finishes disarmed. In the manual check, Esc stops the motor immediately and restores the previous mode.

## BNO055 and GUI calibration

Use the same physical BNO055 setup. The last logged run used SDA 41, SCL 42 and address 0x28. Keep the sensor connected and reuse its calibration if it still reports all four levels at 3. The firmware check restores its temporary layout, so verify the real IMU instance and calibrated samples before starting the GUI check.

### Firmware calibration and persistence (F6)

- **Run.** `python host/test/imu_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --sda 41 --scl 42 --address 0x28 --calibration-wait 300` on normal firmware. Add `--stack-wait 45` for stack observation. The mock and `--missing-sensor` workflows passed on the bare board. On 2026-11-26 the real sensor passed with `--skip-calibration`. The full calibration attempt stayed at 0/3/3/3, as it did in a separate sensor app. Full calibration and exact profile readback from the calibrated sensor remain open. [Previous runs](hardware-log.md)
- **Needs.** BNO055, suitable I2C wiring/pull-ups
- **Verify.** Check the signal groups with the sensor stationary. Reach 3/3/3/3, apply the profile and test boot restore in CONFIG. Verify recovery to NDOF and restoration of the layout and settings.
- **Pass.** Fresh samples have plausible quaternion, gravity and temperature values. All four levels reach 3 before capture. The CONFIG profile reads back exactly and all staged parameters survive SAVE and reboot. Mode changes and cleanup pass, and every task retains more than 1 KB of stack space. Check physical orientation and calibration quality on the sensor.

### BNO055 measurement scaling (#136)

- **Status.** Pending a physical BNO055. The 2026-12-04 read-only check found the documented loops-only board on COM3, on the prior firmware.
- **Run.** Use normal firmware with the measurement scale parameters and a real BNO055 in NDOF. With the device disarmed and the sensor stationary, record a fresh `gravity.z` sample with the Z axis vertical and set `calibration.gravity_scale_z` to 2. Check fresh samples, SAVE, reboot, and check again. Change the divisor in RAM and REVERT. Restore the original divisors, subscription group and layout afterward.
- **Pass.** `gravity.z` is half the baseline within stationary sensor variation, including after SAVE/reboot and again after REVERT. X/Y gravity and the fused orientation still track the same stationary pose. On riggu, compare repeated marked turns with gyro Z at unity and with the measured divisor. The scaled integral should agree with the physical turn within repeatability before switching the EKF back to `/imu`.

### Shared BNO055 and aux I2C bus (#153)

- **Deferred.** A physical BNO055 is unavailable. The H723 bare case also
  needs the M11 aux harness disconnected and approval for the direct run.
  The S3 bare IMU regression needs COM3 returned to its main-controller
  firmware and its bare inventory pins verified unconnected.
- **Aux link prerequisite.** Recheck the connected H723 and COM3 aux before
  trying the shared sensor case. The 2026-12-17 aux-only check on the H723's
  installed firmware never reached cyclic and restored the saved layout.
- **Run.** Verify the sensor by itself on `bus.i2c` using F6. Then, under
  the bench lock and with the motor and driver supply off, use one
  `bus.i2c` for `link.aux` and `imu.i2c` (model `bno055`) on the same non-real-time
  loop. Use distinct addresses and the clock the aux image expects. Follow
  the [bench rules](../docs/bench.md#hil-pin-approval).
- **Pass.** Record fresh finite IMU samples, advancing aux good-cycle
  counts with no unexpected lost cycles, loop max runtime and overruns,
  and bus diagnostics over a stable run. There should be no `BusFault`
  or `BusOverloaded` at the accepted clock and loop rate. Disarmed
  calibration and mode changes work, and cleanup restores the saved
  layout. On the bare H723, `bus.i2c` runs and an absent BNO055 reports
  `InitFailed` with ARM refused.
- **Startup recovery.** On each main board, confirm that an approved transient
  SDA hold during the first probe can clear before startup finishes and that
  the IMU publishes on the first loop tick. A hold that survives the startup
  recovery attempt still prevents ARM, and the failed IMU releases its claim.

### GUI calibration and orientation (H2f)

- **Run.** In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware and the real `imu.i2c` (model `bno055`) on the sensor loop in NDOF with no unsaved changes. Substitute its ref if different from `48:0`. The dry run passed on vdev with a calibrated `imu.mock` (`_IMU=114:0`, `_CAL_WAIT=30`), a type since retired.

   ```powershell
   $env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COM3'
   $env:DRIVELINK_GUI_BENCH_IMU = '48:0'
   $env:DRIVELINK_GUI_BENCH_CAL_WAIT = '300'
   & '<path to gui_panel_tests.exe>' benchCalibration
   ```

- **Needs.** BNO055, suitable I2C wiring/pull-ups
- **Verify.** Calibrate as needed while the script prints levels every 5 s. In the panel, Read at 3/3/3/3, Export and Import that file, and Apply (write, then apply). Check the new sample and staged `calibration.*` parameters, then REVERT. During calibration motions, manually check the levels, orientation preview against the physical axes and heading convention. Also try a file from another device, Cancel when applying, and Esc during Apply.
- **Pass.** Read, Export and Apply succeed at 3/3/3/3. Re-importing the exported file shows no warnings. The panel reports "Applied" with fresh samples, staged parameters match the file, levels stay at 3 and cleanup leaves no unsaved changes. In manual checks, preview axes turn with the sensor, yaw increases clockwise, the other-device warning appears and Cancel sends nothing.

## MPU6050

### MPU6050 breakout (imu_i2c I3 and I6 to I8)

- **Status.** Deferred (2026-12-21, I3 Part 2 B3 attempt): tested on a GY-521
  (`WHO_AM_I = 0x68` on `SDA 41`, `SCL 42`, `AD0 = GND`). Without external
  pull-ups the bus hit `BusFault` (`SDA=0, SCL=0`). With `1 kΩ` and `4.7 kΩ`
  pull-ups to `3V3`, both `3.3 V` and `5 V` on `VCC`, `PLL X` and internal
  `8 MHz` RC (`CLKSEL = 0`), `unit 0`/`1`, and `100`/`200`/`400 kHz`, a diag
  trace showed the chip returning to `PWR_MGMT_1 = 0x40` (sleep) after `wake()`
  (`10 ms`: `0x68` NACKs; `50/100 ms`: `WHO_AM_I=0x68, PWR_MGMT_1=0x40,
  INT_ENABLE=0x00, INT_STATUS=0x00`; config readback `0x00000000`). Brief
  working windows confirmed `start()`, `|accel| 10.07 m/s²`, `|gyro| 0.064
  rad/s`, `29 °C`, `available 0xB0`, `sample_count = 66`, `WrongModel` refusal,
  and sensor loop `max_run_us = 684 µs` (`0` overruns vs `22 µs` empty).
  Rerun with another MPU6050 breakout or after inspecting the GY-521 power/caps.
- **Needs.** An MPU6050 breakout wired to the S3: SDA 41, SCL 42, 3V3, GND,
  AD0 low (address 0x68), with its pull-ups confirmed. Normal firmware with
  the FIFO (imu_i2c I7 or later); the user watches the unplug and replug,
  and tilts the breakout.
- **Run.** `python host/test/imu_smoke.py --cli <cli> --endpoint serial://COM3
  --modules real --model mpu6050 --sda 41 --scl 42 --address 0x68`, then the
  same with `--recovery`. Record the sensor loop's `max_run_us` with and
  without the instance. The script restores the original layout. Then, with
  the gyro bias set as [imu.md](../docs/protocol/imu.md#mpu6050-orientation)
  says, stream `roll`, `pitch` and `yaw` while the breakout lies flat, is
  held against a marked angle (such as a 45° square) about X and then Y, and
  turns by 90° counter-clockwise seen from above. For the FIFO, stream
  `sample_age_us` and `sample_count` for 60 s at rest at the default 200 Hz,
  and again with `mpu6050.sample_rate_div` 0 (1 kHz). For the bias action, run
  `calibrate_gyro_bias` at rest, SAVE, reboot and read the params back; then
  run it once while the breakout is rocked by hand. Then run both captures
  again from the GUI: the instance's Calibration tab, Capture gyro bias, Start.
- **Pass.** The instance starts. Samples are valid and fresh with
  `sample_count` advancing. At rest, |accel| is 9.81 m/s² ± 1.0 and |gyro|
  is under 0.1 rad/s once the bias is set, with temperature between 0 and 60 °C, and the axes
  match the datasheet's figure (face up, `accel.z` about +9.81 m/s²).
  `available` is exactly `0x2BF`. With the bias set, the script finds the
  fused tilt within 2° of the accel's, a unit quaternion and |linear_accel|
  under 1 m/s². By hand: the marked angle reads within 3°, positive by the
  right-hand rule about each axis; the turn reads +90° ± 5°; and flat again,
  roll and pitch return within 2°. `max_run_us` with the instance stays under
  a tenth of the sensor loop's period, with no overruns. A BNO055 action is refused with
  `WrongModel`. `calibration.accel_scale_z` 2 halves `accel.z`. The MPU6050
  params survive SAVE and reboot. In both 60 s runs `sample_count` advances at
  the loop's rate, `sample_age_us` stays under two loop periods, and
  `FifoOverflow`, `Reinit`, `Stalled` and `BusOverloaded` don't count: this is
  what shows that a burst read stays on the FIFO's data register, which the
  register map doesn't state. The bias action answers OK at rest, |gyro| then
  averages under 0.01 rad/s, and the bias survives the reboot; while rocked it
  answers `Busy/SensorMoving` and leaves the params alone. In the GUI the capture
  at rest ends in "Captured" with live rates near 0; the rocked one is refused
  with "The sensor is moving", and the bias in use stays the same. With `--recovery`, the unplug raises
  `ReadFailed` or `Stalled`, `Reinit` is counted, and valid samples return
  after the replug.
- **Deferred** to imu_i2c I9 (imu_i2c/D-63): this check on the S3, and the same
  on an STM32H723 with a breakout wired to it.
  Bare boards never get a sample, so the fusion's run time is unmeasured until
  then.

## Pi UART, agent and published packages

Use the same Pi 5 and ESP wiring for the UART checks. Connect 3.3 V TX and RX crossed to ESP RX 44 and TX 43 with a common ground. Disconnect the CH343 TX drive and disable the Pi serial console.

1. Run the local-package install and reboot checks, then use that service for Windows discovery.
2. Stop the agent for direct timing and direct CLI baud checks. Start it with automatic baud for the agent path. Restore 921600 on GPIO43/44 before moving on.
3. Run the local-package removal and purge phase after the dependent UART and discovery checks. Start the published apt install on the resulting clean package state and use the apt-installed agent for the ROS checks. Preserve that apt install across releases for the upgrade phase.

### Local package deployment and reboot (H3c)

- **Run.** On the Pi 5 with Ubuntu 26.04 arm64, run `sudo python3 host/test/deploy_check.py --debs <dir with arm64 drivelink-cli and drivelink-agent .debs> --phase install --endpoint serial:///dev/ttyAMA0 --bind 0.0.0.0` (or `--endpoint auto` if it selects GPIO UART). Run `sudo reboot`, then repeat the deployment command with `--phase after-reboot`. Use the printed token and device `check` for [Windows discovery](#windows-discovery-h3b-2). Use the installed CLI with the agent stopped for [clock stability](#clock-stability-on-gpio-uart-f8). Repeat the deployment command with `--phase remove` after the dependent checks. Dry runs passed on WSL with vdev and the CH343.
- **Needs.** The Pi 5 with Ubuntu 26.04, the ESP on its GPIO UART, a PC on the same LAN
- **Verify.** The arm64 packages, the service as `drivelink` under its hardening on a real UART, `--list-ports` naming the UART, an upgrade that leaves the MainPID alone, the service after a reboot, a LAN bind found by the GUI
- **Pass.** Every phase prints PASS. The enabled service initially has no devices. The configured device comes online through the agent, and `info` and `status` succeed with the device disarmed. The upgrade leaves MainPID unchanged. The enabled service and device are online after reboot. Remove keeps `/etc/drivelink`. Purge deletes it and the service user. The discovery and clock results below also cover those parts of H3c.

### Windows discovery (H3b-2)

- **Run.** In PowerShell, substitute the binary path and hardware-specific values. Advertise the LAN-bound Pi agent as `robot-pi` and use the deployment check's token and device. Also run `drivelink-cli agent-browse` and check the Agent tab by hand. Mirrored WSL found the agent from WSL, while `benchDiscovery` on the same PC ended in "not found" as expected. [Discovery bench notes](../docs/bench.md#finding-the-agent-mdns)

   ```powershell
   $env:DRIVELINK_GUI_BENCH_DISCOVER = 'robot-pi'
   $env:DRIVELINK_GUI_BENCH_TOKEN = '<token>'
   $env:DRIVELINK_GUI_BENCH_DEVICE = '<alias>'
   & '<path to gui_remote_tests.exe>' benchDiscovery
   ```

- **Needs.** Pi with the agent installed and Windows PC on the same LAN.
- **Verify.** The Windows GUI discovers the agent's instance, address and version, lists its devices with the token and connects as an observer. Check that `systemctl stop` sends the goodbye that removes the agent. Turning discovery off in Settings stops browsing.
- **Pass.** The GUI finds the agent within 10 s with protocol 3. The device list answers and the GUI connects with no command groups. The agent disappears within two rounds of stopping.

### Clock stability on GPIO UART (F8)

- **Run.** `python host/test/time_smoke.py --cli ./drivelink-cli --endpoint serial:///dev/serial0 --duration 180 --jitter-us 100 --report time-pi-idle.json`, then repeat with `--traffic --report time-pi-traffic.json`. Shared workflow passed on TCP/PTY and bare-board CH343
- **Needs.** Pi GPIO UART at 921600 with the serial console disabled. Use the 3.3 V wiring and CH343 disconnect procedure above.
- **Verify.** Measure idle and loaded clock stability from production I/O timestamps. The metric is the p95 held-out low-RTT midpoint residual.
- **Pass.** Both user-operated runs achieve at least 95% successful pings, a mature drift fit, a residual of at most 100 µs and a prediction change of at most 2 ms. Restore the original settings.

### Baud trials on GPIO UART (Runtime settings 5b (Pi UART))

- **Run.** On the Pi 5 over `/dev/ttyAMA0` (or `/dev/serial0`), with normal v12 firmware and `drivelink-agent` using `"baud": "auto"`: test every baud rate the Pi UART supports through `drivelink-cli` (`set 0:0:48=<rate>`, `save`, `reboot`, `link-confirm`), through `drivelink-agent` (auto-confirm on reconnect), and an unconfirmed trial reverting after 30 s. Restore 921600 on GPIO43/44. Dry run passed on CH343 (Windows and WSL) and Linux PTY vdev
- **Needs.** Pi 5 GPIO UART wired to ESP32-S3 (3.3 V TX/RX crossed to GPIO 44/43, common GND)
- **Verify.** Auto-baud detection on `/dev/ttyAMA0`, baud trials and confirmation through CLI and `drivelink-agent`, unconfirmed revert
- **Pass.** Every supported rate confirms and survives reset. An unconfirmed trial reverts to 921600 within 30 s. The agent keeps the detected rate, and the link returns to 921600 on GPIO43/44 at the end.

### Published apt install and upgrade (H3d)

- **Run.** On the Pi 5 (Ubuntu 26.04 arm64) with DriveLink packages absent, run `sudo python3 host/test/apt_repo_smoke.py --url https://drivelinkorg.github.io/drivelink_v2 --phase install`. Keep that installation and, once a newer release is published, repeat with `--phase upgrade`. The install dry run passed on WSL against a locally signed repository. The upgrade phase needs two published versions. H3c tested the service-PID invariant during a local package upgrade.
- **Needs.** Pi 5 with internet access. The upgrade needs a second published release.
- **Verify.** Check the HTTPS key download and printed fingerprint, the deb822 source for the Pi's codename, and `apt install` of the release's arm64 agent and CLI. Check service state after installation and continuity during `apt upgrade`.
- **Pass.** Every install step prints PASS. The fingerprint matches `packaging/apt/FINGERPRINT` and `systemctl is-active drivelink-agent` reports active. During upgrade, both versions increase, MainPID is unchanged and the restart notice prints.

## Physical UART pin change

Use one external jumper-wired UART adapter setup for all three client paths. Restore the original link between paths. Use the [link recovery procedure](../docs/bench.md#link-trial) if needed.

### UART pin trial via CLI, direct GUI and agent (Runtime settings 5b (real pin change))

- **Run.** Move UART wires during the 120 s pin trial: stage `link.tx_pin` / `link.rx_pin` (e.g., 17/18) via `drivelink-cli` (`set 0:0:49=17 0:0:50=18`, `save`, `reboot`, move wires, `link-confirm`) and through the GUI Device settings card (direct and through `drivelink-agent`), then restore to TX 43 / RX 44 the same way. Dry run passed on Linux PTY vdev (`wires 17 18` scenario) and bad-pin revert passed on bare board
- **Needs.** External USB-UART adapter with jumper wires (disconnect CH343 TX drive, or a board exposing alternate UART headers)
- **Verify.** Move TX/RX to the new GPIOs within the 120 s trial window. Check auto-detection and confirmation on the new pins, persistence after a power cycle and restoration to GPIO43/44.
- **Pass.** `link-confirm` / GUI reports `Confirmed`, `get 0:0:49 0:0:50` reads 17/18 after a reset, then restores cleanly to 921600 on 43/44

## ROS robot on stands and floor

Use the same Pi and installed agent. Start with read-only state on stands, then controlled motion on stands, then floor bring-up. Include a calibrated IMU in these runs to cover orientation and yaw.

### Read-only state on stands (H4a)

- **Run.** On the Pi 5 with the packaged agent and the real ESP (robot on stands with wheels free) for a read-only check. Build the [ROS workspace](../host/ros/drivelink_bringup/README.md) with `colcon build --packages-up-to drivelink_hardware` and source it, then `python3 host/test/ros_state_check.py --device <alias> --token-file /etc/drivelink/token --joint left_wheel=<left label> --joint right_wheel=<right label> --imu imu=<imu label> --state-rate 100 --report ros-state-check.json` (the ROS user in the `drivelink` group). Dry run passed on Jazzy in Docker (2026-11-21): `--mock` against vdev behind the agent, checks 1, 2 and 5 PASS, 3 and 4 SKIPPED
- **Needs.** The Pi with ROS Lyrical, the agent installed, the robot on stands
- **Verify.** Run `ros2_control_node` with the plugin, `joint_state_broadcaster` and `imu_sensor_broadcaster`. Check `/joint_states` and IMU data at the state rate, with the IMU at rest, after turning each wheel one revolution forward by hand, and when tilting the robot nose up.
- **Pass.** Exit 0 with finite values, streams at least 80% of the state rate and quaternion magnitude within 0.02 of 1. At rest, acceleration magnitude is 9.81 ± 0.5 m/s² and angular rate magnitude is below 0.05 rad/s. Each wheel reports +2π ± 15% and below 0.05 rad/s when still. A negative turn reading indicates inverted polarity. Pitch changes 20–40° with the REP 103 sign and the component remains active.

### Command and lease checks on stands (H4b)

- **Run.** On the Pi 5 with the packaged agent and the real ESP with the robot on stands and the wheels off the ground. Follow the first-run procedure and use a controller `duty_limit` of at most 0.2 or `--set-duty-limit`. Source ROS and the workspace, then run `python3 host/test/ros_command_check.py --device <alias> --token-file /etc/drivelink/token --joint left_wheel=<left label> --joint right_wheel=<right label> --confirm-first-run --report ros-command-check.json` as a ROS user in the `drivelink` group. When DDS on a single machine delivers nothing, use `FASTDDS_BUILTIN_TRANSPORTS=SHM`. Dry run passed on Lyrical in WSL (2026-11-21): `--mock` against vdev behind the agent, all 33 results PASS
- **Needs.** The Pi with ROS Lyrical, the agent installed, the robot on stands, motors and encoders wired
- **Verify.** The command path through `ros2_control_node` and `forward_command_controller` per wheel: velocity, position and duty (mode written, ARM on claim, DISARM on release), polarity, a NaN hold, a velocity → position switch while armed (5b), a GUI Take ending the component, the device disarmed on every exit
- **Pass.** Exit 0 with positive velocity within 30% of +2 rad/s, then back under 0.2 rad/s. A +1 rad step reaches within 0.15 rad in 3 s, and duty +0.15 produces positive velocity. The device stays armed and still with no command. After the Take, the component leaves active state within 1 s and the device disarms. Cleanup reads disarmed.

### Robot bring-up from the published packages (H4c / H4d)

- **Install.** Use a release with the arm64 Lyrical packages and follow the [ROS apt setup](https://drivelinkorg.github.io/drivelink_v2/ros/install/). Install `ros-lyrical-ros-base ros-lyrical-drivelink-bringup` with apt. Source `/opt/ros/lyrical/setup.bash` in a fresh terminal. Verify that all four DriveLink ROS packages are at the release's arm64 version and that `ros2 pkg prefix drivelink_bringup` prints `/opt/ros/lyrical`.
- **Run.** `python3 host/test/ros_bringup_check.py --device <alias> --token-file /etc/drivelink/token --left-label <left label> --right-label <right label> --imu-label <imu label> --controllers-file <robot YAML> --report ros-bringup-check.json` from an interactive terminal. The ROS user must be in the `drivelink` group
- **Needs.** Pi, ESP, drive motors and encoders, calibrated IMU, GUI client, clear floor and stands
- **Verify.** Confirm wheels off the floor, current-limited supply, duty cap and power switch. Check forward polarity, then floor travel, IMU yaw, a deliberate DISARM that raises component ERROR, explicit recovery and a GUI Take
- **Pass.** Exit 0. Positive wheel travel, floor odometry within 20% or 3 cm of measured travel, positive IMU yaw after a positive turn, recovery restores drive with a fresh command, and status confirms disarmed after shutdown
- **Record.** One run in the apt environment can supply both H4c's physical bring-up evidence and H4d's packaged launch evidence. For a source-built run, source the workspace and use the same command. Keep H4d open until the apt-installed launch passes. The packaged launch check passed on vdev in both amd64 ROS containers.

## Servo (LEDC PWM)

Use a bare ESP32-S3 board for `S5-1` and `S5-2` (ask before driving output pins; `servo_smoke.py` restores its temporary layout). For `S5-3`, power the servo from an external 5 V current-limited supply sharing GND with the ESP32-S3, keep the horn unobstructed, and verify safe pulse bounds before arming.

### Servo bare-board & pool check (S5-1)

- **Run.** `python host/test/servo_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --no-servo --pwm-pin P --pool-check --stack-wait 45` on normal firmware with `COM4` console logging (`diag.stack_log_s`). On 2026-11-29 the full functional and 8-channel / 4-timer pool workflow passed on the bare board over `COM3` at 1000 Hz (longest tick 230 µs, 0 overruns, layout restored), while `COM4` was absent; only the `COM4` task stack high-water mark observation remains open. [Previous runs](hardware-log.md)
- **Needs.** Bare ESP32-S3 board with `COM3` (protocol) and `COM4` (native USB console for stack marks; no servo required)
- **Verify.** Add/configure/save/reload, unset-pin `InitFailed` stage 1 & ARM refusal (`StartFailed`), 8-channel / 4-timer LEDC pool exhaustion (`InitFailed` stage 2), `ConfigInvalid`, `stop_pwm` / `hold_park`, `release` / `park` actions, `testgen` handoff, watchdog disarm, zero overruns, task stack high-water marks > 1 KB on `COM4`, layout restored.
- **Pass.** All smoke assertions pass, zero loop overruns, longest tick within budget, all task stack marks > 1 KB.

### Servo PWM frequency & pulse-width scope check (S5-2)

- **Automated by.** `test_fixture.py::test_fixture_servo` (`50/100/333 Hz`, `1000/1500/2000 µs` within `±0.2%` / `±1 µs`, `stop_pwm` idle low, and `hold_park`; runs `20261214-121031-b948987` and `20261214-121343-b948987`). Analog slew/ringing waveform inspection under `S5-3` load stays with a scope/LA when needed.
- **Run.** `python host/test/servo_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --no-servo --pwm-pin P --pwm-freq F` at `F = 50, 100, 333` Hz with an oscilloscope or logic analyzer on pin `P` (normal firmware).
- **Needs.** Bare ESP32-S3 board + oscilloscope or logic analyzer
- **Verify.** Measure frequency accuracy, pulse width at `min_angle`, `0`, `max_angle`, `trim`, `invert`, clean low idle level in `stop_pwm` / after `release` / on `DriverFault` / on `ConfigInvalid`, and clean resumption of pulses on the next command after `ledc_stop`.
- **Pass.** Measured frequency within 1% of target, pulse widths within ±3 µs of `applied_pulse_us` (14-bit quantization + clock tolerance), idle output stays cleanly low (0 V) with zero glitches on disarm/release/resume.

### Physical servo bring-up, slew & failsafe (S5-3)

- **Run.** `python host/test/servo_smoke.py --cli <cli> --endpoint serial://COM3 --modules real --confirm-first-run --pwm-pin P --min-us 1000 --max-us 2000` (with servo on an external 5 V current-limited supply sharing GND with ESP32-S3, horn unobstructed).
- **Needs.** RC PWM servo + external 5 V current-limited supply
- **Verify.** Confirm horn stays limp before ARM and on ARM before the first command; moves smoothly to center, limits, and under `max_speed` slew; `release` de-energizes the horn; `park` moves to `park_position`; watchdog timeout stops pulses in `stop_pwm` and holds `park_position` in `hold_park`.
- **Pass.** Smooth, glitch-free mechanical motion matching polarity and limits; safe failsafe behavior verified in both `stop_pwm` and `hold_park`.

## Aux bus bring-up (Phase 5c and 7)

### SPI and I2C bare-board smoke (Phase 5c)

- **Status.** Passed on 2026-12-06 with the bus pins isolated and DriveLink
  on normal firmware. On the COM4 repeat, the main and both loop stacks
  had at least 2,180 bytes free in each layout. The saved layout and loop
  rates were restored. See the [hardware log](hardware-log.md).
- **Run.** On normal Phase 5c firmware, after approval for SPI GPIO10–13,
  I2C GPIO4–5 and BOOT0 GPIO14–15, use
  `python host/test/aux_bus_bench.py --cli <cli> --endpoint serial://COM3 --confirm-bare-board --report <path>`.
  Use a bare board with a clean saved loops-only layout and idle groups.
  Collect stack high-water marks for main and both loops via the native USB
  console when available. Each transport starts from the original layout.
  If a failure leaves a recovery record, keep the pins disconnected,
  recover protocol access with NVS preserved, and run the printed
  `--restore <record>` command on that board.
- **Pass.** On each bus, the master, node and its aux servo start
  after SAVE/reboot. `LinkDown` is the sole active ARM blocker with the
  aux absent. `BusOverloaded` raises at 2 kHz and clears after a second
  of consecutive in-budget ticks at the baseline rate, and
  `BusFault` stays clear with the bus idle. The original saved layout and
  rates are restored, disarmed. Record loop timings and stack marks above
  1 KiB free.

### Two-devkit HIL (Phase 7)

- **Status.** The two-devkit gate passed on 2026-12-06. SPI ran
  10,350 clean exchanges at 10 MHz and 1 kHz. I2C ran 10,004 clean
  exchanges at 100 kHz and 50 Hz. The 400 kHz jumper-only trial lost
  1,627 of 10,268 exchanges. See the [hardware log](hardware-log.md)
  for the protocol, output pad and unloaded ROS results.
- **Run.** Use the [bench procedure](../docs/bench.md#auxiliary-controller-phase-7)
  and retain the device reports, COM5 console logs and digital pad evidence.
  Restore the original layout and settings after each case.

| Check | Status | Pass evidence |
|---|---|---|
| Steady cyclic | Passed on both bare-board profiles. | Run at least 10,000 clean exchanges with zero unexpected losses and loop overruns. SPI node 0 uses 10 MHz / 1 kHz. I2C uses matching master and aux clock settings at 100 kHz / 50 Hz. Record aux service time and more than 1 KiB free on both aux stacks. |
| Reset and CONFIGURE refusal | Passed on both buses | Disarmed reset recovers cyclic with different session IDs. Reserved pin refusal reports the rejected channel and reason and blocks ARM. Device-side ticks stay in budget against the matching HELLO baseline, with at most one record per code per second. |
| Armed link loss, request interruption and watchdog | Protocol passed on both buses. The I2C armed aux-reset case passed at 100 kHz / 50 Hz. | Fault disarms DriveLink, LinkLost clears, fault acknowledgement succeeds, and LinkDown blocks ARM while the link is down. Verify the aux watchdog latch and record its reported automatic timeout. |
| Unloaded output pins | SPI and matched-rate I2C servo pad checks passed. SPI motor-pad watchdog check passed. | Observe commanded pulses, servo stop and park after DISARM and watchdog, and SPI PWM and enable held low until explicit re-arm and a fresh command. |
| I2C held SDA, held SCL and missing response | Protocol passed | Held lines report clear attempts; reopening after release returns to cyclic. The aux-in-reset test reports aborts and resumes without a bus clear or reopen. |
| I2C straps and absent peer | Passed with both straps at 100 kHz / 50 Hz. | Repeat the single-aux baseline on the matched jumper-only profile at each strap. Require absent-address aborts, zero healthy-node losses in the window, zero reopens and a return to steady cyclic traffic. |
| WSL agent and unloaded ROS | Agent passed on both buses. Unloaded SPI ROS passed. | Discovery and link state agree with the direct session. With all actuator pins unloaded, publish finite stationary joint state from the aux-backed cascade joint, exercise controller activation and a zero velocity command, and verify disarm on teardown. Return COM3 to Windows. |

### Three-microcontroller digital fixture (Phase 12)

Use the two S3 endpoints and the RP2350 HIL fixture (it replaced the
STM32H723 on 2026-12-10). Qualify the fixture on
clean baseline traffic at each chosen clock before using its timestamps
or injected faults. Keep the raw digital traces and measured resolution.

| Check | Pass evidence |
|---|---|
| Wire timing and watchdog | Decode cyclic and packed transfers on both buses, measure I2C HELLO duration, and time the last valid request to safe outputs and the watchdog flag. SPI may show one stale reply after the watchdog trip. |
| PWM and reversal | Measure unloaded servo command, stop and park timing on both buses. On SPI, verify the aux missed the selected zero-duty frame, then capture at least one full PWM period at zero before DIR changes. Capture enable and the watchdog-forced interval through explicit re-arm. |
| I2C recovery waveforms | Capture SDA held, SDA released during clear, SCL held, and an abort with both lines high. Verify bounded waits, at most nine clear clocks, STOP when the lines permit it, and resumed cyclic traffic. Record clear/reopen counts and recovery times. |
| Malformed peer reply | With each strap, show a malformed completed reply and a healthy reply in the same recreation window. Verify the healthy reply suppresses reopens and retains cyclic traffic. |

The F411 aux on I2C (aux_controller D-21): Phase 9d ran the F411's I2C
`steady`, the four recovery cases, the straps without the malformed part
and two aux on one bus. These wait for the fixture, with the F411 at 0x30
on the H723's I2C1 (`aux_hil_bench.py --main h723 --transport i2c`, the
F411 I2C image matching `--i2c-hz`):

| Check | Pass evidence |
|---|---|
| F411 I2C link timing | `hello`, `reset`, `watchdog` and `link-loss` with the criteria of the S3 rows above: HELLO duration, the last valid request to safe outputs and the watchdog flag, the servo's stop or park. |
| F411 I2C closed loop, disarmed | `closed-loop` at `--i2c-hz 100000` on the `i2c_100khz` image, as the [Phase 8c follow-up](#closed-loop-disarmed-follow-up-phase-8c) asks of the S3, with the F411's console timing. The script sets the H723's `bus.i2c` `timeout_ms` to 20, because the full exchange takes about 14.4 ms; its `Timeouts` counter doesn't grow. |
| Malformed peer reply at each F411 strap | As the row above, at 0x30, 0x31, 0x32 and 0x33 (`peer` with its malformed part). |
| Mid-reply cut on the shared bus | With the F411 and the S3 on one bus (`pair`), cut a read part-way with the fixture. The F411's `partial` grows, its next reply starts at its first byte, both nodes return to clean cyclic and the other node loses no cycles. |

ROM recovery with a wired BOOT0 (aux_controller/D-48): on Phase 11's bench the
user holds the F411's BOOT0 button and the main's `boot0` pin is unconnected.
With the H723's `boot0` wired to the F411's BOOT0 (and a pull-down):

| Check | Pass evidence |
|---|---|
| F411 recovery over SPI and over I2C | `aux_hil_bench.py --case recover` on each bus with nobody at the button. The F411 enters its ROM bootloader each time and starts its own firmware after the recovery; `boot0` is low at every other time, also while the main reboots. |

### M2b relocated bus backends

**Status.** Deferred. The [M2b validation](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m2b.md#validation)
used a bare ESP32-S3. Re-run the applicable checks with the relocated
ESP-IDF backends and record the firmware revision and evidence in the
[hardware log](hardware-log.md).

| Check | When | Pass evidence |
|---|---|---|
| SPI cyclic exchange and teardown | Aux Phase 12 / HIL Phase E, with the two S3 endpoints and a qualified digital fixture | Decode valid cyclic replies. On aligned clocks, match each reported CS timestamp to the falling edge for its own exchange and record the timing error and fixture resolution. Tear down with a transfer pending. The driver relinquishes DMA storage before device removal, and the bus starts and exchanges again. |
| I2C absent peer | Aux Phase 12 / HIL Phase E | An absent address increments the abort count while a healthy peer keeps exchanging with zero unexpected losses. Clear and reopen counts stay unchanged. |
| I2C held line | Aux Phase 12 / HIL Phase E | Hold SDA and SCL separately. Each raises the bus fault and triggers bounded clear attempts. After release, the controller reopens, reattaches its peers and resumes cyclic traffic. Capture the clear waveform and record recovery and reopen counts. |
| BNO055 samples | Next physical BNO055 session | See the [shared I2C criteria](#shared-bno055-and-aux-i2c-bus-153). |

### M4b2 aux link v3 on the devkit pair

**Status.** Deferred to [HIL Phase E](hil_automation/roadmap.md#phase-e--aux-bus-tap-and-fault-injection-f8). COM5 was absent during M4b2 validation on
2026-12-11 and the promotion port check on 2026-12-12. Use matching v3
main and aux images, with the driver supply off and the outputs unloaded.

| Check | When | Pass evidence |
|---|---|---|
| Two-devkit steady, reset and servo cases, disarmed | HIL Phase E, when the aux devkit and qualified [Phase 7 setup](../docs/bench.md#auxiliary-controller-phase-7) are available | SPI and I2C each report the matching board ID and table CRC-32 and start the requested explicit units. Verify 10,000 clean exchanges (SPI 10 MHz at 1 kHz and matched jumper I2C 100 kHz at 50 Hz), a disarmed reset that recovers cyclic, expected servo pulses on the unloaded pads and more than 1 KiB free on both aux task stacks. |

### S3 aux at `-Os` (issue 427)

**Status.** Deferred to [HIL Phase E](hil_automation/roadmap.md#phase-e--aux-bus-tap-and-fault-injection-f8): the S3 aux
(COM5) was not connected on 2026-12-25, when its images moved from `-Og` to
`-Os`. Use matching main and aux images, with the driver supply off and the
outputs unloaded.

| Check | When | Pass evidence |
|---|---|---|
| Two-devkit steady, reset and watchdog cases, SPI and I2C | HIL Phase E, or the next session with the S3 aux connected | The [two-devkit HIL](#two-devkit-hil-phase-7) criteria: 10,000 clean exchanges with zero unexpected losses and overruns, a disarmed reset that recovers cyclic, the watchdog latch, and more than 1 KiB free on both aux tasks. Delete `aux_controller/targets/esp32s3/build/*/sdkconfig` before building, and confirm `CONFIG_COMPILER_OPTIMIZATION_SIZE` in each build's `config/sdkconfig.h`. Run the steady case on an `-Og` build of the same commit in the same session too: the link task's longest service on the COM5 console at `-Os` is no longer than there. |

### M4 review fixes bare-board checks

**Status.** Deferred by user approval for the M4 review-fix follow-up PR (`fix_m4_review_findings` into `multi_controller-v13`). Run on an unloaded bare ESP32-S3 with matching v13 firmware and host CLI, verify restoration of the saved layout and disarmed state, and record evidence in [hardware-log.md](hardware-log.md).

| Check | Command / equipment | Pass evidence |
|---|---|---|
| `HIL-STACK-NORMAL`, `HIL-STACK-BENCH` (`test_loop_affinity.py::test_loop_affinity_link`, `test_loop_affinity.py::test_loop_affinity_bench`) | `python tools/hil.py run --suite bare --only test_loop_affinity` on unloaded ESP32-S3 | Cached fixed task handles and loop `TaskHandle_t` (`GetTaskStats`) report accurate stack marks (`> 1 KiB` free) and placement on normal and bench firmware (Finding 4). |
| `HIL-CORE-SMOKE`, `HIL-CONFORMANCE-GPIO` (`test_core.py::test_hardware_smoke`, `test_conformance.py::test_conformance_gpio`) | `python tools/hil.py run --suite bare --only test_core test_conformance` on unloaded ESP32-S3 with unconnected GPIOs | Discovery reports updated S3 `hwcaps_hash` (`0xBAD5DBE9`) and `bus.spi` local-GPIO / SPI3 3-CS limit validation passes (Finding 7). |
| `HIL-OTA` (`test_ota.py::test_ota_bench`) | Explicit production OTA bench run with matching baseline and candidate images | Streaming `AppDescriptorScanner` with 512 B `OtaService::m_scratch` passes upload and descriptor verification (Finding 5); confirmation, rollback, and `layout_invalid` auto-confirm hold-back behave as specified (Finding 3). |

### Aux equipment-dependent follow-up

These checks need equipment beyond the digital fixture. Preserve their
original outcomes and criteria separately from the Phase 7 and 12 gates.

| Check | Needs | Pass evidence |
|---|---|---|
| Nominal 400 kHz I2C | External pull-ups and the normal harness | At 400 kHz and 100 Hz, record 10,000 clean exchanges with zero overruns, a clean absent-peer window for each strap, and nominal armed reset and unloaded servo fallback. Rerun any timed fixture case whose result depends on the nominal rate. |
| Powered motor and physical ROS | Motor, encoder, driver, current-limited supply and hardware cutoff | Check encoder polarity at low duty, then SPI cascade velocity tracking. Run the physical ROS command check for state, motion tracking and disarm on teardown. |
| Powered servo | Servo and its supply | Verify physical stop and park response under power on both buses. |

### Closed-loop disarmed follow-up (Phase 8c)

The initial disarmed smoke passed on SPI and I2C on 2026-12-07. The
follow-up requires 10,000 clean full-telemetry exchanges with no loop
overruns on SPI at 10 MHz / 1 kHz and matched-rate I2C at 100 kHz / 50 Hz.
Capture the loss counters around reconfiguration. On each transport
capture COM4 stack marks at 4,096 and 3,072 configured bytes, with more
than 1 KiB free on the link loop in each run. Capture COM5 aux timing
and verify advancing control ticks with no new misses or timer errors
in the steady window. Restore firmware, the saved layout and logging.

### Powered closed-loop acceptance (Phase 12)

Complete this gate before promotion. Use the motor, encoder, driver,
current-limited supply and hardware cutoff. Start with a DriveLink loop
stack of at least 4,096 bytes. Read DriveLink stack high-water marks
via `cli task-stats` (`GetTaskStats`) and aux control timing on COM5 during every powered run. Repeat
the powered procedure with the F411 target using its corresponding
timing evidence.

| Check | Pass evidence |
|---|---|
| Step and mode changes on SPI and I2C | Record both transports' closed-loop velocity and position responses and compare with the local cascade using the same motor and limits. Show bounded duty and a fresh command after each mode switch. |
| Live gains, watchdog and link loss | Confirm a new run uses the acknowledged gains. Record PWM and driver enable going low after watchdog and link loss while moving, with outputs held off until explicit re-arm and a fresh command. |
| Tune and ROS | Discover the controller by descriptor names, record a Tune run and commanded ROS tracking, then show disarmed teardown. |

## Fixture review follow-up verification

Verified on `2026-12-14` (Phase C2b Steps 3–4, `fixture` `20261214-121031-b948987`, `nightly` `20261214-121343-b948987`) on the unloaded RP2350 Pico 2 (`4BDA4C051B115DBB`, `COM11`, `0.3.2+gb948987.dirty` including the RP2350 DMA-abort `transfer_count` ordering fix in `capture_hw.cpp`/`quad_hw.cpp`) and ESP32-S3 (`1cdbd446ff38`, `COM3`) with `330 Ω` series resistors installed on self-qual (`GP0→GP2`, `GP1→GP3`) and Harness v1 (`GP6–10 → S3 GPIO39, 40, 16, 17, 18`, `GP18 → S3 EN`, `GP19 → S3 GPIO0`, common `GND`; [hardware log](hardware-log.md), `C:/hil/state/c2b-step3-evidence.json`, `C:/hil/state/c2b-step4-evidence.json`):

- Passed: `!dtr` RX/queue/GPIO teardown across `quad_start`, long `QUAD_GLITCH_REQ`, and raw `RESET_TARGET` `ENTER_BOOTLOADER` (unwired target 1); physical USB unplug/replug teardown during `10 kHz` `quad_start` (`COM11` re-enumerated with `quad_status().active=false` and passing `SELF_QUAL`); `100 kHz` streamed bulk-loss saturation (`115920` dropped bulk edges + clean restart); immediate `capture_stop()` final-edge capture (`11/11` high, `10/10` low, `0` dropped); `70 s` acquisition expiry (`ERR_BAD_ARG` + clean restart); `20 ns × 10,000` generator burst (`actual_width_ns=20`, `emitted=10000`, `tx_underrun_count=0`); finite (`100,000`) and continuous (`250,635`) `500 kHz` runs across DMA handoffs with `0` underruns; high-state release/restart (`0x600`, `2 → 100` edges); `60.5 s` `GET_CLOCK` (`24.7 ppm`); `5/20/25/100 kHz` PWM (`25.2 ppm`); `50 Hz` servo (`999.724 / 1500.200 / 1999.463 µs`); and all 9 automated Harness v1 fixture cases in `fixture` and `nightly`.
- Open / unverified without extra equipment or elevation:
  - Physical `20 ns` pulse waveform on `GP9`/`GP10` (requires oscilloscope or high-speed logic analyzer; C2b accepts Pico generator telemetry + S3 encoder counts).
  - Host-initiated USB bus reset and suspend teardown without removing VBUS power (`pnputil /disable-device` returned `Access is denied.` under the non-admin shell; physical USB unplug/replug and `!dtr` teardowns passed).

## ESP32-S3 images V1: fragments and the 4 MB layout

**Status.** Verified on the bench N16R8 S3 (`COM3`, `1cdbd446ff38`) in [V9](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/esp32s3_images/roadmap.md#v9--hardware-and-hil-last) (`2aa6a2a3`); running `r2-xip` on an R2 board and the no-PSRAM fallback remain deferred until an R2/R0 board joins the bench.

| Check | Command / equipment | Result / pass evidence |
|---|---|---|
| Generic image boots on the 4 MB table | `python tools/bench_fw.py normal --image generic` on the unloaded bench S3 | **Passed (V9):** booted (`78bb66085520fa28` / `66641a3f2bbbbb40`), `GET_INFO` v14 (`image: "esp32s3"`), `ota-status` capacity `2031616` (`0x1F0000`), NVS layout intact. |
| r8-xip image boots | `python tools/bench_fw.py normal` on the bench S3 | **Passed (V9):** booted (`cc7a1baa07c42366`) with XiP from PSRAM, `capture_capacity: 4194304`, F7b 1-ref/SAVE `52/89 us` vs generic `93/421 us`. |
| r2-xip image on octal PSRAM | `python tools/bench_fw.py normal --image r2-xip` on the N16R8 bench S3 | **Passed negative check (V9):** boot stopped cleanly before `app_main` at PSRAM init (`rst:0xc`); `bench_fw.py normal` restored `r8-xip`. **Deferred:** running `r2-xip` itself and no-PSRAM fallback (no R2/R0 board). |
| OTA from a board on the F9 16 MB table | Restored 16 MB bootloader + partition table (`0x0`–`0x9000`), erased `otadata`, flashed 4 MB `generic` at `0x20000`, ran `ota_smoke.py` | **Passed (V9):** `ota-status` showed `capacity 4194304`; 4 MB-configured `generic` candidate wrote, booted, confirmed from `ota_1` (`0x420000`), rolled back, preserved NVS; USB `bench_fw.py normal` returned to 4 MB table (`2031616`). |

## ESP32-S3 images V2: bench_fw.py `--image`

**Status.** Passed in [V9](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/esp32s3_images/roadmap.md#v9--hardware-and-hil-last) on `COM3` (`2aa6a2a3`).

| Check | Command / equipment | Result / pass evidence |
|---|---|---|
| r8-xip bench firmware | `python tools/bench_fw.py bench`, then `normal`, on the bench S3 | **Passed (V9):** `bench` (`469032b5d2eace02`) accepted `bench-crash` (`result 0`) and `exit-safe-mode`; restored `normal` refused `bench-crash` (`1, 9`). |
| r8-xip debug firmware | `python tools/bench_fw.py debug`, then `tools/jtag.py info` / `tasks` / `print '$dbreakc0' '$dbreakc1'` | **Passed (V9):** OpenOCD attached over native USB (`1C:DB:D4:46:FF:38`), matched `build_debug_r8-xip/drivelink_v2.elf` (`a3a7804c3fa81823`), `$dbreakc0 = $dbreakc1 = 0` (both watchpoints free); restored `normal`. |
| r8-xip OTA candidate | `python tools/bench_fw.py ota-image` and `ota_smoke` via `hil.py run --suite nightly` | **Passed (V9):** `test_ota.py::test_ota_bench` passed in `20261215-114548-2aa6a2a` with `build_r8-xip` baseline and `build_ota_r8-xip` candidate. |
| HIL runner on r8-xip | `python tools/hil.py run --suite bare` and `--suite nightly` on `COM3` (4 MB table) | **Passed (V9):** partition check accepted board; `bare` (`20261215-104835-2aa6a2a`, `22 pass, 1 deferred`), `bare --generic` (`20261215-110124-2aa6a2a`, `44 pass, 2 deferred`), `nightly` (`20261215-114548-2aa6a2a`, `72 pass, 18 deferred`). |

## ESP32-S3 images V7: HIL runner on both images

**Status.** Passed in [V9](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/esp32s3_images/roadmap.md#v9--hardware-and-hil-last) (`2aa6a2a3`); the 9×2 Pico 2 fixture cases in `nightly` stayed skipped/deferred (`missing equipment: fixture`, Pico 2 unplugged by user during V9).

| Check | Command / equipment | Result / pass evidence |
|---|---|---|
| Nightly on both images | `python tools/hil.py run --suite nightly --ota-baseline ... --ota-candidate ...` on `COM3` (fixture skipped via temporary inventory) | **Passed (V9, bare + UART):** `20261215-114548-2aa6a2a` (`72 pass, 18 deferred`, `0` reruns; `hil.py review` exit `0`); lists `normal`, `bench`, `hil-app`, `generic`; all non-fixture `normal` cases passed on both `r8-xip` and `generic`; `test_ota_bench` deferred on `generic` only; restored `r8-xip` normal. Fixture cases deferred (`Pico 2` unplugged). |
| Changed-path run on generic | `python tools/hil.py affected 99420b8a` and `python tools/hil.py run --suite bare --generic` | **Passed (V9):** `affected` printed `generic: bare cases also run on generic`; `20261215-110124-2aa6a2a` passed `44` bare cases (`22` on `r8-xip` + `22` on `generic`, OTA deferred). |
| Release check | `python tools/hil.py release-check` at `2aa6a2a3` and `99420b8a` | **Passed (V9):** exited `0` at `2aa6a2a3` naming `20261215-114548-2aa6a2a` on `r8-xip and generic`; exited `1` at `99420b8a` stating missing nightly. |
| Stack baseline on generic | `20261215-114548-2aa6a2a` | **Passed (V9):** `generic` min free stack `1564 B` (`diag`), `normal` `1552 B` (`diag`), `bench` `1488 B` (`diag`); cleared baseline floor. |

## Board state

On 2026-12-26, `static_analysis` Phase Q1 Part 2 (PR #473,
`static_analysis-phase-q1`, `efc048d2`) left the bench as follows
(`bench.local.toml` not edited):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): confirmed normal `esp32s3-r8-xip`
  (`0.3.2+gefc048d`, build `9b1fe31450e5251c`, slot `0`, protocol `v15`,
  `descriptor_hash 2709918128`), saved `1000/100 Hz` loops-only layout
  (`control`, `sensor`), disarmed, `bench-crash` refused.
- WeAct MiniSTM32H723 (`COM10`) and Black Pill F411 (`COM13`): connected, not
  used. S3 aux (`COM5`) and Pico 2 (`COM11`): absent. See the
  [hardware log](hardware-log.md).

On 2026-12-25, `imu_i2c` Phase I7 Part 2 (PR #404, `imu_i2c-phase-i7`,
`7f0d8b6d`) left the bench as follows (`bench.local.toml` not edited):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): confirmed normal `esp32s3-r8-xip`
  (`0.3.2+g7f0d8b6`, build `1c92e853468021f9`, slot `0`, protocol `v15`,
  `descriptor_hash 2353216282`), saved `1000/100 Hz` loops-only layout
  (`control`, `sensor`), disarmed, `bench-crash` refused.
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g7f0d8b6`, build `732d198415282361`, slot `1`, OTA,
  protocol `v15`, `descriptor_hash 2353216282`), saved `1000/100 Hz` loops-only
  layout (`control`, `sensor`), disarmed, `bench-crash` refused. Aux harness
  lines (`PB8`, `PB9`, `PB12–PB15`, `PD10`) are disconnected.
- F411 and S3 aux: absent; Pico 2 (`COM11`): idle. See the
  [hardware log](hardware-log.md).

On 2026-12-25, issue 427 (PR #449, `c2f92f03`) left the main ESP32-S3
(`1cdbd446ff38`, `COM3`) as follows; no other board was used:
- Confirmed normal `esp32s3-r8-xip` (`0.3.2+gc2f92f0`, build
  `5d7c25f89be56b21`, slot `0`, protocol `v15`), built at `-Os`, its
  earlier `1000/100 Hz` loops-only layout, disarmed, `bench-crash` refused.

On 2026-12-24, the PR #411 stall check put the main ESP32-S3 (`COM3`) back to the
issue 397 state below: the same image file (build `14caf3a21e4dbcf8`), layout and
settings, disarmed, `bench-stall` refused. No other board was used.

On 2026-12-24, issue 397 (PR #405, `e7c3cc39`) left the main ESP32-S3
(`1cdbd446ff38`, `COM3`) as follows; no other board was used:
- Confirmed normal `esp32s3-r8-xip` (`0.3.2+ge7c3cc3`, build
  `14caf3a21e4dbcf8`, slot `0`, protocol `v15`, `descriptor_hash 2654651543`),
  its earlier `1000/100 Hz` loops-only layout, disarmed, `bench-crash` refused.

On 2026-12-24, `imu_i2c` Phase I5 Part 2 (PR #389, `imu_i2c-phase-i5`,
`f6dbd8f0`) left the bench as follows (`bench.local.toml` not edited):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): confirmed normal `esp32s3-r8-xip`
  (`0.3.2+gf6dbd8f`, build `439d796113ec16e0`, slot `0`, protocol `v15`,
  `descriptor_hash 2654651543`), saved `1000/100 Hz` loops-only layout
  (`control`, `sensor`; leftover `jhg`/`fd`/`hh`/`spi`/`aux` instances were
  cleared with user approval before B0), disarmed, `bench-crash` refused.
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+gf6dbd8f`, build `2c3e9c7207930337`, slot `0`, OTA,
  protocol `v15`, `descriptor_hash 2654651543`), saved `1000/100 Hz` loops-only
  layout (`control`, `sensor`), disarmed, `bench-crash` refused.
- F411 and S3 aux: absent; Pico 2 (`COM11`): idle. See the
  [hardware log](hardware-log.md).

On 2026-12-24, `imu_i2c` Phase I6 Part 2 (PR #390, `imu_i2c-phase-i6`) left
the bench as follows (evidence in `C:\hil\state\i6-bench-20261224\`;
`bench.local.toml` not edited):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g01b0f69`, build `28b1a4b762d6a2d4`, slot `0`), saved
  `1000/100 Hz` loops-only layout, disarmed. The user disconnected the aux
  lines (PB8, PB9, PB12–PB15, PD10) for the bare run; they are still off.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): confirmed normal `esp32s3-r8-xip`
  (`0.3.2+g6df0322`, build `3249fa90b660941c`, slot `0`, protocol `v15`),
  disarmed. It had `0.3.2+gac48c98` (`v14`), which the current CLI cannot
  read. Its saved layout is the one found on it (three `actuator.pwm_dir`
  `jhg`/`fd`/`hh`, `bus.spi` `spi`, `link.aux` `aux`, which reports LinkDown):
  set aside for B1 and written back from an NVS dump.
- F411, S3 aux and Pico 2: not used; the F411 did not enumerate a serial port.

On 2026-12-24, `aux_controller` Phase 11 Part 2 (PR #355,
`aux_controller-phase-11`, `1f028eda`) left the bench as follows
(`C:\hil\bench.local.toml` restored; evidence in
`C:\hil\state\aux-11-bench-20261223\`):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g1f028ed`, build `d58386c407cb34d7`, slot `1`, USB CDC
  link, core v15, aux link v4), saved `1000/100 Hz` loops-only layout
  (`control`, `sensor`), disarmed (`arm_state 0`, `active_errors 0`, `0`
  overruns). Slot `0` holds a test build of the same I2C fix, made before its
  commit.
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  ROM DFU `355A377A3534`): running `boot_i2c` (`0.3.2`) + 400 kHz `i2c` app
  (`0.3.2+gdb667d4`, build `a109262b2f390c0f`, `node_id=0x30`, `straps=0x0`,
  `i2c_hz=400000`), SPI2 and I2C2 wires connected, `PB0`/`PB1` open.
- S3 aux devkit (`1cdbd446eba8`, `5B5E080134`, `COM5`): untouched on its I2C
  image (`0x28`), powered on USB beside the shared I2C bus.
- H723 `PE15` is still wired to the S3 aux's `EN` (added for this phase);
  `PD5` (`boot0`) is unconnected.
- RP2350 Pico 2 (`4bda4c051b115dbb`, `COM11`): idle on Fixture Protocol v4.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): absent. See the
  [hardware log](hardware-log.md).

On 2026-12-23, issue #373's H723 pinless conformance and stack checks passed on
COM10. The original H723 app `623ce819d21d19c8`, slot 1, and saved layout below
were verified after restore. COM3 enumerated but did not answer the firmware
probe. See the [hardware log](hardware-log.md).

On 2026-12-22, `aux_controller` Phase 10b1 Part 2 (PR #353,
`aux_controller-phase-10b1`, `0a962a92`) left the bench as follows
(`C:\hil\bench.local.toml` restored from backup; evidence in
`C:\hil\state\aux-10b1-bench-20261222\`):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g0a962a9`, build `623ce819d21d19c8`, slot `1`, USB CDC
  link, core v15, aux link v4), saved `1000/100 Hz` loops-only layout
  (`control`, `sensor`), disarmed (`arm_state 0`, `active_errors 0`, `0`
  overruns).
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  ROM DFU `355A377A3534`): running `boot_i2c` (`0.3.2`) + 400 kHz `i2c` app
  (`0.3.2+g0a962a9`, build `cbd288dc1598dace`, `node_id=0x30`, `straps=0x0`,
  `i2c_hz=400000`, `requested=1 installed=1`, `sha_us=147531`,
  `console=1948 B`), both SPI2 and I2C2 wires connected, `PB0`/`PB1` open,
  optional loopback unwired.
- S3 aux devkit (`1cdbd446eba8`, `5B5E080134`, `COM5`): running `0a962a92`
  400 kHz `i2c` image (aux link v4, `0x28`), kept powered on USB beside the
  shared I2C bus.
- RP2350 Pico 2 (`4bda4c051b115dbb`, `COM11`): idle on Fixture Protocol v4.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): absent. See the
  [hardware log](hardware-log.md).

On 2026-12-22, `aux_controller` Phase 10a Part 2 (PR #338, `aux_controller-phase-10a`,
`7f8a23af`) left the bench as follows (`C:\hil\bench.local.toml` restored from
backup; evidence in `C:\hil\state\aux-10a-bench-20261222\`):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g98e06b7`, build `03cf7841c728839b`, slot `1`, USB CDC
  link, aux link v4), saved `1000/100 Hz` loops-only layout (`control`,
  `sensor`), disarmed (`arm_state 0`, `active_errors 0`, `0` overruns).
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  ROM DFU `355A377A3534`): running `boot_i2c` (`0.3.2`) + 400 kHz `i2c` app
  (`build 9bcf6a1f45012d3c`, `node_id=0x30`, `straps=0x0`, `i2c_hz=400000`,
  `sha_us=147398`, `console=1948 B`), both SPI2 and I2C2 wires connected,
  `PB0`/`PB1` open, optional loopback unwired.
- S3 aux devkit (`1cdbd446eba8`, `5B5E080134`, `COM5`): untouched on its I2C
  image (`0x28`), kept powered on USB beside the shared I2C bus.
- RP2350 Pico 2 (`4bda4c051b115dbb`, `COM11`): idle on Fixture Protocol v4.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): absent. See the
  [hardware log](hardware-log.md).

On 2026-12-21, `imu_i2c` Phase I3 Part 2 (`claude/busy-heisenberg-mdw46b`,
`06faee81`, #335) left both boards disarmed on their `1000/100 Hz` loops-only
layout (`control`, `sensor`, `0` errors/overruns), running `0.3.2+g06faee8`
(`descriptor_hash 1743948019`, protocol `v14`):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): restored to clean normal
  `esp32s3-r8-xip` (`0.3.2+g06faee8`, build `feb93140627bd953`, slot `0`,
  `bench-crash` refused); type `48` verified with `model` (`102`) and
  `mpu6050.*` (`103–112`). Unplug the GY-521 breakout when done testing.
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g06faee8`, build `293dceab1e5f9b9b`, slot `1`, USB CDC
  link, `descriptor_hash 1743948019`); type `48` verified with `model` (`102`)
  and `mpu6050.*` (`103–112`).
- Pico 2 fixture (`COM11`) present; F411 and S3 aux devkit (`5B5E080134`)
  absent. See the [hardware log](hardware-log.md).

On 2026-12-21, the H723 SAVE diagnostics change (issue 319, `077fbcdd`) left the
bench as follows:
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed running
  `stm32h723` (`0.3.2+g077fbcd`, build `90e087bf161c623a`, slot 0,
  `pending_confirm false`), disarmed on the `1000/100 Hz` loops-only layout
  (`control`, `sensor`, `0:0:4` back at `200`, `0` errors/overruns). See the
  [hardware log](hardware-log.md).

On 2026-12-21, `aux_controller` Phase 9d Part 2 (`aux_controller-phase-9d`,
`bf45306b`) left the bench as follows (`C:\hil\bench.local.toml` untouched;
runs used `C:\hil\state\aux-9d-bench-20261221\bench-9d.toml`):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+gdc859c5`, build `90d47dc6efe7ed37`, USB CDC link), saved
  `1000/100 Hz` loops-only layout (`control`, `sensor`), disarmed
  (`active_errors 0`, `overruns 0/0`).
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  ROM DFU `355A377A3534`): running `bf45306b` I2C 400 kHz aux image
  (`build ea151f6d6f067281`, `node_id=0x30`, `straps=0x0`, `i2c_hz=400000`),
  both SPI2 and I2C2 wires connected, `PB0`/`PB1` open.
- S3 aux devkit (`1cdbd446eba8`, `5B5E080134`, `COM5`): running `bf45306b`
  I2C 400 kHz aux image (`build c5c22ba2`, `node_id=0x28`, `straps=0x0`,
  `400000 Hz assumed`), shared I2C1 wires connected.
- RP2350 Pico 2 (`4bda4c051b115dbb`, `COM11`): idle on Fixture Protocol v4.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): absent. See the
  [hardware log](hardware-log.md).

On 2026-12-21, X4 Part 2 (PR #332, `claude/nifty-euler-892q1a`, `1e2420bf`)
left the bench as follows (`C:\hil\bench.local.toml` restored from backup):
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+gdc859c5`, device `build_id` `90d47dc6efe7ed37`, ELF
  `fe45488e060abb28`, slot `1`, USB CDC link), saved `1000/100 Hz` loops-only
  layout (`control`, `sensor`), disarmed, `bench-crash` refused.
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  ROM DFU `355A377A3534`): flashed with `1e2420b` SPI aux image (`aux_fw_version`
  `770`, `build_id` `1643084508`).
- RP2350 Raspberry Pi Pico 2 (`4bda4c051b115dbb`, `COM11`, `1209:0011`):
  reflashed from `debugprobe` back to HIL Fixture Protocol v4 (`1e2420b`), idle.
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): confirmed normal `esp32s3-r8-xip`
  (`1e2420b`, build `6005a7014ea84cf4`, slot `0`), saved `1000/100 Hz`
  loops-only layout, disarmed, `bench-crash` refused (unplugged during B3/B4).
- S3 aux devkit (`1cdbd446eba8`, `5B5E080134`, `COM5`): unplugged before
  `build/spi` could be restored, so it is currently left on `1e2420b`
  `build/i2c_100khz` (reflash `aux-spi` on next connection). See the
  [hardware log](hardware-log.md).

On 2026-12-20, `imu_i2c` Phase I2 Part 2 (`imu_i2c-phase-i2`, `9a0fa52f`,
merged with `origin/main` at `15eb471d`) left both boards bare, unloaded, and
disarmed on their `1000/100 Hz` loops-only layout (`control`, `sensor`, `0`
errors/overruns):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): restored to normal
  `esp32s3-r8-xip` (`0.3.2+g9a0fa52`, ELF
  `6bef900860c2c4ae8ad70b869281a0989748bc5d459485775d7cb3de3cb92fd3`, slot `0`,
  `bench-crash` refused); type `48` verified as `imu.i2c` (`78` items, `model`
  id `102`, `address` `40–105`, retired ids `1, 2, 4, 5, 7` absent).
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g9a0fa52`, build `1837c1d94418b8fe`, slot `0`, USB CDC
  link, `descriptor_hash 602931357`).
- S3 aux devkit (`5B5E080134`), Pico 2 fixture and F411 were absent. See the
  [hardware log](hardware-log.md).

On 2026-12-20, `aux_controller` Phase 9b Part 2 (`aux_controller-phase-9b`,
`52446f72`) left both boards disconnected, unloaded, and disarmed on their
`1000/100 Hz` loops-only layout (`control`, `sensor`, `0` errors/overruns):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`, used temporarily as S3 aux during 9b):
  restored to normal `esp32s3-r8-xip` (`0.3.2+g52446f7`, build
  `4f239e3381923c5b`, protocol `v14`, `closed_groups 3`).
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g7e0c7bf`, build `872925d5a34551d0`, USB CDC link).
- `C:\hil\bench.local.toml` was left untouched (runs used temporary
  `C:\hil\state\aux-9b-bench-20261220\bench-9b.toml`). S3 aux devkit
  (`5B5E080134`), Pico 2 fixture and F411 were absent. See the
  [hardware log](hardware-log.md).

On 2026-12-20, `aux_controller` Phase 9a Part 2 (`aux_controller-phase-9a`,
`8155b122` / `bced5f87`) left the bench as follows:
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g8155b12`, build `30c73754be256ddf`, slot 0,
  `pending_confirm false`), confirmed USB link (`link_transport 2`), saved
  `1000/100 Hz` loops-only layout (`control`, `sensor`), `watchdog_ms 200`,
  disarmed (`arm_state 0`, `active_errors 0`, `0` overruns).
- WeAct Black Pill STM32F411CEU6 (`4a0026000c51343530373435`, `COM13`,
  `USB 1209:000F`, ROM DFU serial `355A377A3534`): added `[boards.f411]` to
  `C:\hil\bench.local.toml`, running normal F411 skeleton (`0.3.2+gbced5f8`,
  build `81222ba8d63bcba9`), 1 Hz `PC13` LED blink and 1 Hz CDC heartbeat.
- RP2350 Raspberry Pi Pico 2 (`4bda4c051b115dbb`, `COM12`, `2E8A:000C`):
  temporarily flashed with `debugprobe_on_pico2.uf2` (v2.3.1) for F411 SWD
  diagnosis and left on `debugprobe` per user request (SWD jumpers removed;
  reflash fixture firmware before the next Pico HIL fixture run). Main S3 and
  S3 aux devkit were absent. See the [hardware log](hardware-log.md).

On 2026-12-19, PR #324 Part 2 (`claude/friendly-bell-swv6t4`, `7c8708d0`) left
both unloaded boards on confirmed normal firmware with the saved `1000/100 Hz`
loops-only layout (`control`, `sensor`), disarmed (`bench-crash` refused):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): normal `esp32s3-r8-xip`
  (`0.3.2+g7c8708d`, build `4fa3161a7a6a98e3`, slot 0, protocol `v14`,
  `closed_groups 3`), passing all 27 selected `bare-bench` cases with 0 reruns
  and 0 `Busy`/`StagingBusy` hits (`20261219-091923-7c8708d`; `test_ota_bench`
  deferred without explicit OTA images; min free stack `1,528 B`). Also ran
  `test_imu_mock` and `test_imu_missing_sensor`, clearing the M11 deferred S3
  BNO055 adapter regression.
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+g7c8708d`, build `39396bfc495206aa`, slot 1, protocol
  `v14`, USB CDC link), passing all 7 `bare` cases including
  `test_conformance_pinless` with 0 reruns and 0 `Busy`/`StagingBusy` hits
  (`20261219-093839-7c8708d`; min free stack `1,976 B`, `core_cfg 4,488 B`).
  See the [hardware log](hardware-log.md).

On 2026-12-19, X3 B3 (`code_duplication-phase-x3`, review fixes `f69cbe1e`) left
both unloaded boards on confirmed normal firmware with the saved `1000/100 Hz`
loops-only layout (`control`, `sensor`), disarmed (`bench-crash` refused):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`): normal `esp32s3-r8-xip`
  (`0.3.2+gf69cbe1`, build `f86a09e831134f35`, slot 0, protocol `v14`,
  `closed_groups 3`), passing all 10 affected bare cases, including
  `HIL-TESTGEN-MOCK` and `HIL-CAPTURE-MOCK` (`20261219-064920-f69cbe1`).
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): the `f69cbe1e`
  loader (boot ABI 1, 19,640 B) and confirmed normal `stm32h723`
  (`0.3.2+g0ab1040`, build `4a8db7339c298f29`, slot 0, USB CDC link), passing
  `HIL-H723-MOTOR`, `HIL-H723-SHARED`, `HIL-H723-CDC` and `HIL-H723-STACK`
  (`20261219-072430-0ab1040`, min free stack `1,976 B`). The new loader passed
  an OTA install, a rollback, a confirmed install and the adoption of an app
  written over DFU (`C:/hil/state/x3-loader-20261219/`). An install or rollback
  interrupted by a reset was not run: it needs the fixture.
  `test_conformance_pinless` was not run.
- `HIL-H723-STACK` fails its first attempt when it runs in the boot that
  confirmed an OTA update: the confirm leaves `core_cfg` at `4,040 B` free,
  below the `4,456 B` baseline less its 256 B allowance. Builds from before X3
  do the same, and a reboot first gives `4,488 B`.

On 2026-12-19, X3 Part 2 (`code_duplication-phase-x3`, `b291ce43`) left both
unloaded boards on confirmed normal firmware with the saved `1000/100 Hz`
loops-only layout (`control`, `sensor`), disarmed (`bench-crash` refused):
- Main ESP32-S3 (`1cdbd446ff38`, `COM3`, serial `5B5E053328`): normal
  `esp32s3-r8-xip` (`0.3.2+gb291ce4`, build `84d0bf58714b2001`, slot 0,
  protocol `v14`, `closed_groups 3`), passing all 8 affected bare cases
  (`20261219-053459-b291ce4`, 7 pass + 1 pass-after-rerun on `S5-1-FUNCTION`).
- WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`): confirmed normal
  `stm32h723` (`0.3.2+gb291ce4`, build `50c40df9601a0ed4`, slot 0, protocol
  `v14`, USB CDC link), passing `HIL-H723-MOTOR`, `HIL-H723-SHARED`,
  `HIL-H723-CDC` and `HIL-H723-STACK` (`20261219-054132-b291ce4`, min free
  stack `1,976 B`). See the [hardware log](hardware-log.md).

On 2026-12-19, X2 Part 2 (`code_duplication-phase-x2`, `5bffa400`) returned the
main ESP32-S3 (`1cdbd446ff38`, `COM3`, serial `5B5E053328`) to normal
`esp32s3-r8-xip` (`0.3.2+g5bffa40`, build `32cf2b2317ecc752`, slot 0, protocol
`v14`, `closed_groups 3`) with the saved `1000/100 Hz` loops-only layout
(`control`, `sensor`), disarmed (`bench-crash` refused), passing
`HIL-PROTOCOL` and `HIL-CORE-SMOKE` (`20261219-044512-5bffa40`). See the
[hardware log](hardware-log.md).

On 2026-12-17, #153 setup repurposed the S3 on COM3 as a 400 kHz I2C aux
(`246439ef`, build `0906f45e`, address `0x28`) for the H723. Its previous
flash contents were backed up before programming. The hardware log links
the flash and startup evidence.

On 2026-12-17, M14 Part 2 (`multi_controller-phase-m14`, `76894409`) left
the WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`) on confirmed
normal `stm32h723` (`0.3.2+g7689440`, build `2bbc0df490f219af`, slot 1,
`pending_confirm false`), confirmed USB link (`link_transport 2`,
`link_trial_ms 0`), saved `1000/100 Hz` loops-only layout (`control`,
`sensor`), disarmed (`arm_state 0`, `active_errors 0`, `0` overruns). The
M14 `PD8`/`PD9`/`GND` jumpers were removed and `[boards.h723.uart_link]`
was taken out of `C:\hil\bench.local.toml`. The Pico 2 (`COM11`) released
the main S3's `EN` (`lines_state 0`), and the main S3 (`5B5E053328`, `COM3`,
currently on older protocol `v12` firmware) booted and answered at `921600`
baud. See the [hardware log](hardware-log.md).

On 2026-12-17, M11 Session B (`multi_controller-phase-m11`, `b4b7243e`) left
the WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`) on confirmed
normal `stm32h723` (`0.3.2+gb4b7243`, build `4f27ca0b687d4dec`, slot 0) with
the saved `1000/100 Hz` loops-only layout (`control`, `sensor`), disarmed
(`arm_state 0`, `active_errors 0`). The S3 aux devkit (`1cdbd446eba8`, `COM5`,
serial `5B5E080134`) was restored to production `aux-spi` (`0.3.2+gb4b7243`,
build `a8c7a356`), with the M11 SPI2/I2C1/PD10 harness wired and declared in
`C:\hil\bench.local.toml` (`[boards.h723.harness.aux_roles]` and
`[boards.aux]`). The Pico 2 (`COM11`) remained wired from M10b (unused). The
main S3 (`5B5E053328`) was absent. See the [hardware log](hardware-log.md).

On 2026-12-16, M10b run `20261216-134137-3fa183a` left the H723 on confirmed
normal `5591f9889199ec65` (slot 0) with the saved `1000/100 Hz` loops-only
layout and disarm verified. The Pico 2 remained on Fixture Protocol v4 with
the M10b harness wired and the bare servo pin on PA10. The main S3 was absent.
See the [hardware log](hardware-log.md).

On 2026-12-16, M10a (`multi_controller-phase-m10a`) left the WeAct
MiniSTM32H723 (`13003b000251353036343835`, `COM10`) on its loader and normal
app from `fe0b43d` (full `bench_fw.py h723 --erase` from `8131a5a`, then the
runner's app updates; app build `714267d1d27b20c8`), protocol `v14`, its saved
`1000/100 Hz` loops-only layout, disarmed. Its inventory declares the ten M10a
roles unconnected. An app built after M9c needs a loader from M9c on: the V9
(`2aa6a2a`) loader held both `8131a5a` and `main` apps at 8 blinks until the
full flash. The main S3 and the Pico fixture were not connected.

On 2026-12-15, ESP32-S3 images **V9** (`esp32s3_images-phase-V9`, `2aa6a2a3`) left the unloaded main ESP32-S3 (`1cdbd446ff38`, `COM3`, 4 MB partition table `capacity 2031616`) running confirmed `normal` `esp32s3-r8-xip` (`0.3.2+g2aa6a2a`, `build_id` `cc7a1baa07c42366`, protocol `v14`, `closed_groups 3`, `flags 4`, `slot 0`) with its saved `1000/100 Hz` loops-only layout, `watchdog_ms 200`, disarmed (`arm_state 0`, `flags 0`, `active_errors 0`, `bench-crash` refused `1, 9`). It also flashed the WeAct MiniSTM32H723 (`13003b000251353036343835`, `COM10`) over ROM DFU (`bench_fw.py h723 --erase`, full loader + app) to V6 normal `stm32h723` (`0.3.2+g2aa6a2a`, `build_id` `ee24d9bcafb5c3da`, protocol `v14`, `slot 1`) with its saved `1000/100 Hz` loops-only layout, disarmed. See [hardware-log.md](hardware-log.md).

On 2026-12-14 the M8 S3 nightly on COM3 finished on the verified normal
image from clean commit `cefb04a8` (`5ad2533cc9d7b4b5` build ID), with the
saved settings and layout restored and the board disarmed. Harness v1
remained qualified. See the [hardware log](hardware-log.md) for run
`20261214-144351-cefb04a`.

On 2026-12-14, HIL Phase C2b qualified Harness v1 on `desk-1` with `330 Ω` series resistors (`GP0→GP2`, `GP1→GP3`, `GP6–10 → S3 GPIO39, 40, 16, 17, 18`, `GP18 → S3 EN`, `GP19 → S3 GPIO0`, common `GND`) and updated `C:\hil\bench.local.toml` to `harness.revision = "v1"`, bare `harness.roles` using verified unconnected `pwm = 6`, `dir = 7`, `imu_sda = 8`, `imu_scl = 9`, `harness.fixture_roles = {pwm = 39, dir = 40, servo = 16, enc_a = 17, enc_b = 18}`, `18` `harness.unconnected` pins (`14` eligible `motor_smoke.POOL_PINS`), and `equipment.tags = ["bare", "fixture"]`. Pico 2 (`4BDA4C051B115DBB`, `board_id` `4bda4c051b115dbb`, `COM11`) runs updated `0.3.2+gb948987.dirty` fixture firmware (including the DMA-abort `transfer_count` fix). Main S3 (`1cdbd446ff38`, `COM3`) was restored after `--suite nightly` (`20261214-121343-b948987`) to `normal` (`fea81b402e9b075013e7c98fe79ed6249dfc7d0c1e1488108df80472b1bc29a5`, `0.3.2+gb948987.dirty`), factory `1000/100 Hz` loops-only layout, disarmed, `bench-crash` refused. WeAct MiniSTM32H723 (`COM10`) was untouched.

On 2026-12-14, HIL Phase C2a upgraded the RP2350 Raspberry Pi Pico 2 HIL
fixture (`4BDA4C051B115DBB`, `board_id` `4bda4c051b115dbb`, `COM11`, `1209:0011`)
to Protocol v2 firmware `0.3.2+g408d2fd`, added `[fixture]` (`reset_targets.main = 0`)
to `C:\hil\bench.local.toml` (keeping `harness.revision = "none"` and
`equipment.tags = ["bare"]`), and verified capture, `PinPolicy` refusals,
quadrature/glitch (`500 kHz` / `0` underruns), `60 s` host clock sanity (`24.5 ppm`),
and `!dtr` Hi-Z teardown ([hardware log](hardware-log.md)). Current wiring still
uses direct jumper wires (no `330 Ω` resistors on hand) on the self-qualification
loop (`GP0↔GP2`, `GP1↔GP3`) and open-drain S3 reset lines (common `GND`,
`GP18→S3 EN`, `GP19→S3 GPIO0`); `330 Ω` series resistors remain recommended
before wiring Harness v1 signal channels in C2b. All S3 signal pins
(`39/40/41/42/47/16/17/18/8/9/21`) remain unwired. The main S3 (`1cdbd446ff38`,
`COM3`) was reflashed to current `main` Core v13 `normal` (`0.3.2+g408d2fd`,
`build_id` `4c86ce5fd4b6f7a6`, `flags=4`, `1000/100 Hz` loops-only layout saved,
disarmed, `bench-crash` refused `1, 9`); the WeAct MiniSTM32H723 (`COM10`) was
untouched and unwired during C2a.

On 2026-12-13, M7c (`010ad001`) left the main S3 (`1cdbd446ff38`) on COM3 with
normal core v13 firmware `0.3.2+g010ad00` (ELF `753fbc3bb3374e101a2e87f4cd2be9cd434413a59dd8c90d37fd0d0b31381225`)
and the original saved `1000/100 Hz` loops-only layout, disarmed, `bench-crash`
refused (`C:/hil/state/20261213-052838-010ad00/report.json`, `27` pass, `0`
reruns, `1` deferred `test_ota_bench`, min free stack `1552 B` on `diag`).
It also left the unloaded WeAct MiniSTM32H723 V1.2 (`13003B000251353036343835`,
DFU SN `357334493035`) on COM10 with the v5 sector-0 loader and normal core v13
firmware `0.3.2+g010ad00` (`build_id` `8fb6ccd8db75528f`), factory `1000/100 Hz`
loops-only layout (`watchdog_ms 200`), disarmed, `bench-crash` refused (`1, 9`).

On 2026-12-12, M5 left the main S3 (`1cdbd446ff38`) on COM3 with normal core v13
firmware `0.3.2+g24f42cb` (ELF `25a0302788389f516531b39262bdb1ac6d7a7b239613227e3a6561aed4f7ac00`,
`CONFIG_ESP_CONSOLE_NONE=y`, `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`,
`CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y`) and the original saved `1000/100 Hz`
loops-only layout, disarmed. COM4 no longer carries a firmware console (native
USB stays active for `jtag.py` and flashing); `C:\hil\bench.local.toml` was
updated to drop `boards.main.console` and the `"console"` tag. COM5 was absent.
The [hardware log](hardware-log.md) records the M5 `bare-bench` (`26` pass, `1`
pass-after-rerun `test_motor_mock_stall`, `1` deferred `test_ota_bench`) and
`jtag.py info` runs.

On 2026-12-11, M4b2 left the main S3 on COM3 with normal core v13 firmware
`0.3.2+g89fda5e` (build `3cea0ddee64d97f07`) and the original saved
1,000/100 Hz loops-only layout, disarmed. COM4 provided the console. COM5
was absent. The [hardware log](hardware-log.md) records the three main S3 runs.

On 2026-12-11, M4b1 left the main S3 on COM3 with normal core v13 firmware
`0.3.2+gd84cd7a` (build `c94be4495398ae25`; the uncommitted changes were
plans and the guide only) and the original saved layout, disarmed, with
`diag.stack_log_s` at 30 s. The bare-bench suite passed 27 cases and the
UART campaign 22. The explicit-unit pool and frequency checks passed, and
with a 13-module layout saved `main` kept 2072 B and `core_cfg` 2460 B free.
Explicit-image OTA stays in M4c, and the aux pair check moves to M4b2. See
the [hardware log](hardware-log.md).

On 2026-12-11, M4a left the main S3 on COM3 with normal core v13 firmware
`0.3.2+g1cec209` (ELF `cb157422dbe06d24`) and the original saved layout,
disarmed. COM4 remains the console. The bare suite and standalone UART
campaign each passed 22 cases. The S3 ROM loader answered on COM3 after
`REBOOT_TO_LOADER`. Explicit-image OTA stays in M4c. See the
[hardware log](hardware-log.md).

On 2026-12-10, M3b left the main ESP32-S3 on COM3 with normal firmware
`0.3.2+gfef0a2e` (ELF `3b4cbe33fee49383`) and COM4 available for the console.
The bare suite passed 22 cases, with pins now checked on the hwcaps S3
devkit board (GPIO 19 still refused). The runner verified the saved layout,
disarm and refusal of the bench crash command. The explicit-image OTA case
stays in M4c. See the [hardware log](hardware-log.md).

On 2026-12-10, M2b left the main ESP32-S3 on COM3 with normal firmware
`0.3.2+gbc05c43` (ELF `6cc09fa5d807cb2f`) and COM4 available for the console.
The bare and standalone UART campaigns each passed 22 cases. The runner
verified the saved layout, disarm and refusal of the bench crash command.
The explicit-image OTA case stays in M4c. See the [hardware log](hardware-log.md).

On 2026-12-10, M2a left the main ESP32-S3 on COM3 with normal firmware
`0.3.2+g29b00b3` (ELF `c4d1798b93b5af10`) and COM4 available for the console.
The runner verified the saved layout, disarm and refusal of the bench crash
command. The bare and standalone UART campaigns each passed 22 cases. The
explicit-image OTA case stays in M4c. See the [hardware log](hardware-log.md).

On 2026-12-10, M1 left the main ESP32-S3 on COM3 with normal firmware
`0.3.2+gd496b15` (ELF `43a48e7f516f4f35`), the saved layout restored and
the board disarmed. The normal image refused the bench crash command.
The bare suite passed 22 cases. The explicit-image OTA case remains in
M4c's S3 gate for confirmation, interrupted update and rollback with the
saved layout preserved. See the [hardware log](hardware-log.md).

Phase 7 on 2026-12-06 left COM3 (`1cdbd446ff38`) on normal DriveLink
`0.3.1+gb9fdadc` (build `841ff1adbe3fddf5`, core v12), disarmed
with the original loops-only layout, control at 1,000 Hz and sensor at
100 Hz. COM4 enumerated as its native USB console. COM5
(`1cdbd446eba8`) was returned to the production SPI build
`1d831bd5` at node 0. Both bus harnesses are connected. Both
devkits are bare. See the [hardware log](hardware-log.md) and
[bench ports](../docs/bench.md) for the restore evidence and port mapping.

Phase 8a restored both of those firmware images and the saved loops-only
layout, with DriveLink disarmed. COM3 and COM5 enumerated and the native
COM4 console was absent after the run. See the [hardware log](hardware-log.md).

Phase 8b verified both original flash images after its two-bus regression.
COM3 returned to the saved disarmed layout and COM5 to the original SPI
image. See the [hardware log](hardware-log.md).

Phase 8c verified both original flash images after the disarmed closed-loop
smoke. COM3 returned to the saved disarmed loops-only layout at 1,000/100 Hz.
COM5 returned to its original SPI image. The harness remained bare.

On 2026-12-08 the Phase A1 normal image was written to the main board
through its native USB port, COM4. Flash verification passed. The latest
COM3 smoke campaign verified firmware `0.3.2+gec1f566.dirty`, build
`2c0f9bdb8a8b9527`, and a disarmed loops-only layout at 1,000/100 Hz with
idle groups after every run. COM3 and COM5 enumerated after the campaign.
The Phase A2 pytest bench run on COM3 (`5B5E053328`) verified the same
firmware and disarmed 1,000/100 Hz loops-only layout after cleanup; COM4 and
COM5 were absent during the A2 run. See the [hardware log](hardware-log.md).

A WeAct MiniSTM32H723 V1.2 (STM32H723VGT6, Device ID `0x483`, SN `357334493035`) is on the bench for multi-controller support ([roadmap](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/roadmap.md)). On 2026-12-11, M6 (`88f6e0d`) read default option bytes (`RDP=0xAA`, `TCM_AXI_SHARED=0x0`, `IWDG1_SW=0x1`, `BOOT_CM7_ADD0=0x8000000`), flashed `drivelink_h723_loader` (`0x08000000`) and `drivelink_h723_app` (`0x08020000`) via ROM USB DFU (`tools/bench_fw.py h723`), verified all 7 bring-up checks (`LoaderNoValidApp` 2 blinks, `NRST` and `-s 0x08000000` boot paths, USB power-cycle POR/BOR SRAM4 guard, K1 `UDF #0` 7 blinks + `NRST` recovery, and K1 `>= 2 s` software jump to `0x1FF09800` staying in DFU past ~4 s IWDG), and left the board bare running the healthy `1 Hz` heartbeat app. On 2026-12-12, the M6 review-fix branch (`multi_controller-phase-m6-review`) re-verified all 6 H723 checks (including M4 scoped `--app-only --erase` `[1 7]` and M5 loader self-reset + `isPeripheralResetClean()`) and left the board bare running the healthy `1 Hz` heartbeat app. See [hardware-log.md](hardware-log.md).


## M7a H723 USB CDC and recovery

Cleared in M7b and M7c except the loader 3-fault/3-hang hold and standalone
BOOT0 recovery checks (moved to M9 alongside the bootloader work) and
unconnected USB-power checks (covered in M7b). M7c verified Windows UID/CDC
descriptors, 100-ping (`median 190.0 µs`, `p95 332 µs`, `max 869 µs`),
`--reconnect --leave-partial` across host `pnputil` disable/enable
(`recovery_s 37.402`, zero stale pre-reconnect traffic), task stack marks
via `GetTaskStats` (min `2276 B` free), steady heap across USB restarts
(`57424 B`), and S3 `bare-bench` on the shared Link/CoreLink/diag build (`27`
pass, `0` reruns). See [hardware-log.md](hardware-log.md).

## M7b H723 NOR, timers and watchdog

Cleared on hardware across M7b and M7c (except the equipment-dependent items
assigned below). M7c cleared the deferred `watchdog`, `timer`, and `core_cfg`
stack high-water marks via `GetTaskStats` (`2704`, `2780`, `4792 B` free;
min `2276 B` on `diag`) and ran the M7c timer-service stages (all free slots at
one deadline, mutual cancel during dispatch, `10,000 × 500 µs`, `10,000 × 1 kHz`,
`1,000 × 100 Hz`) and `starve` (`link_rx` single IWDG reset). Remaining
unrun items: blank-device first-format / second flash variant / scratch erase
reset / NCS/WP#/HOLD# / compaction checks move to M9; `late-start` /
`tim5-stall` / loader hold retests move to M9; fixture-timed checks move to M8.

## M7c H723 Core, USB-loss DISARM and qualification

**M7c bench evidence from 2026-12-13** on the unloaded WeAct MiniSTM32H723 V1.2 (`COM10`,
UID `13003B000251353036343835`) with pinless types only and on the main ESP32-S3
(`COM3`, `bare-bench`, `27` pass, `0` reruns). See [hardware-log.md](hardware-log.md)
and [M7c bench steps](../docs/bench.md#m7c-core-usb-loss-disarm-and-qualification):

- `bench_fw.py h723 --via-port COM10`: flashed via `REBOOT_TO_LOADER` matching
  derived DFU SN `357334493035`; `info` reported WeAct (`board_id 4`),
  STM32H723 (`mcu_kind 3`), `build_id 8fb6ccd8db75528f`, and `hwcaps_hash 478402055`;
  `ota-status` reported `Idle`, `capacity 0` (D-121).
- `task-stats`: all 8 fixed tasks and `core_loop_0`/`core_loop_1` exceeded
  `1 KiB` free (min `2276 B` on `diag`; `watchdog 2704 B`, `timer 2780 B`,
  `core_cfg 4792 B`). `heap-stats`: `58112 B` baseline/restored, `55688 B`
  with 3 saved mocks (`53592 B` min across REVERT), `57424 B` steady across
  USB restart, `50688 B` min during `selftest`.
- Mock layout (`actuator.mock`, `feedback.mock`, `controller.cascade_pid`) and
  params persisted across `SAVE` + `reboot`, `REVERT` restored staged param,
  `FACTORY_RESET` + `reboot` restored factory loops-only; `h723_conformance.py`
  passed (`5` pinless types, `12` catalog types absent).
- Armed host-side `pnputil` detach (`watchdog_ms 1000`, `arm 245 ms`,
  `disable 315 ms`): disarmed to `arm_state 0`, `last_disarm_reason 2`
  (`Watchdog`), one `core.UsbLinkLost` (`code 264`), `0` `WatchdogTimeout`,
  continuous `uptime_us`, re-arm OK.
- `--startup-test crash` (`BenchCrash`): `crash-record` gave `kind 1`,
  `pc 0x080219ac`, `elf_sha256 7ecf444a42f8c134...`; `jtag.py decode` printed
  `core::platform::benchCrash()` at `platform_hooks.cpp:87`; with no matching
  ELF available, decode was refused (exit `2`).
- `time_smoke.py` passed idle (`220` samples, `0` timeouts, `rtt_p95_us 309.0`,
  `residual_p95_us 55.15`, `prediction_change_p95_us 11.20`) and `--traffic`
  (`220` samples, `0` timeouts, `rtt_p95_us 279.0`, `residual_p95_us 47.31`,
  `prediction_change_p95_us 3.38`, `0` overruns, `longest_tick_us 53`);
  CDC 100-ping (`median 190.0 µs`, `p95 332 µs`, `max 869 µs`) and
  `--reconnect --leave-partial` (`recovery_s 37.402`, `post` median `172.0 µs`,
  `p95 254 µs`, `max 864 µs`, status frames counted) passed.
- `--startup-test selftest` blinked `11 / 1 / 2 / 2` (pass, mounted KV counter
  `22`, M7c timer-service stages + `500 µs` timer; short-K1 digit readout
  skipped); `--startup-test starve` produced one IWDG reset naming `link_rx`
  with continuous uptime afterwards.
- Restored normal `8fb6ccd8db75528f` on `COM10` (factory `1000/100 Hz`
  loops-only, `watchdog_ms 200`, disarmed, `bench-crash` refused `1, 9`).

Deferred after review:
- Isolated Core-loop starvation. In the H723 crash image, stall a priority-1
  pinless loop on the unloaded, disarmed board. Require exactly one IWDG reset,
  that loop's task name in `crash-record`, and stable uptime after recovery.
- Rerun H723 startup and USB-loss qualification and the affected S3 bare-board
  cases on the review-fix image. Keep the existing bench evidence tied to the
  builds recorded in the hardware log.

Moved out of M7c, since they need equipment the bench does not have: the
second flash variant and blank-device first format go to M9; the wired
fixture items and Linux agent USB device check go to M8.

## ESP32-S3 images: pin groups (V5)

**Status.** Passed in [V9](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/esp32s3_images/roadmap.md#v9--hardware-and-hil-last) on the bench S3 (`COM3`, `r8-xip`, `2aa6a2a3`).

| Check | Command / equipment | Result / pass evidence |
|---|---|---|
| Both pin groups close at boot on octal PSRAM | `drivelink-cli --endpoint serial://COM3 add 33 tmp_pwm 0`, `set 33:0:6=0`, then `set 33:0:1=<33\|37\|26\|4>`, `discard`, `reboot` | **Passed (V9):** `GPIO33`, `37`, and `26` were each refused (`exit 5`, `detail 24` `GpioNotAllowed`) keeping `255`; `GPIO4` succeeded (`4`). Original `1000/100 Hz` loops-only layout restored. `info` reported `"closed_groups": 3`. |

## ESP32-S3 images: image name and closed groups (V6)

**Status.** Passed in [V9](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/esp32s3_images/roadmap.md#v9--hardware-and-hil-last) (`2aa6a2a3`). Note: migrating an M9a+ H723 from format 1 to format 2 requires flashing **both** the sector-0 loader and app (`bench_fw.py h723 --erase`), because the pre-V6 format-1 loader rejects format-2 app descriptors when the NOR journal has `installed.valid = true`.

| Check | Command / equipment | Result / pass evidence |
|---|---|---|
| One USB flash moves each board to V6 | S3: `python tools/bench_fw.py normal` (USB); H723: `python tools/bench_fw.py h723 --erase` via ROM DFU | **Passed (V9):** pre-flash v13 CLI `ota-upload` refused V6 file (`exit 2`); post-flash S3 (`COM3`) and H723 (`COM10`) answered with `protocol_version: 14`, saved layouts intact. |
| GET_INFO reports the image and both groups closed | `drivelink-cli info --json` on S3 (`COM3`) and H723 (`COM10`) | **Passed (V9):** S3 generic: `"image": "esp32s3"`, `"closed_groups": 3`; S3 `r8-xip`: `"image": "esp32s3-r8-xip"`, `"closed_groups": 3`; H723: `"image": "stm32h723"`. |
| The CLI warns on a mismatched OTA file | `drivelink-cli ota-upload firmware/targets/esp32s3/build_r2-xip/drivelink_v2.bin --upload-only` and `--no-confirm` on `r8-xip` | **Passed (V9):** stderr printed `Warning: the file is the esp32s3-r2-xip image but the device runs esp32s3-r8-xip ...` and JSON included `image_warning`; forced `--no-confirm` reboot failed at boot and bootloader rolled back cleanly to `r8-xip`. |
| The GUI shows the image and PSRAM pins | **Manual check** — DriveLink GUI connected to `serial://COM3` | **Passed (V9, manual):** verified by user against `gui-v6-manual-checklist.md` (Device page showed Image & PSRAM pins `GPIO26, GPIO33–37`, OTA dialog showed `build_r2-xip` mismatch warning, closed cleanly disarmed). |

## M8 two-board HIL qualification

The WeAct returned on COM10 on 2026-12-14. The Windows protocol and USB CDC
identities matched UID `13003b000251353036343835`. The bench inventory now has
its pinless `h723` entry, with GPIO declarations left for M10's physical
inventory review. The S3 remained on COM3 and the Pico fixture on COM11.

The S3 passed 58 cases in `20261214-144351-cefb04a`, including the nine
qualified fixture cases and all 22 UART cases, with zero reruns. The
explicit-image OTA case was deferred. `hil.py review` verified the report
and restoration. See the [hardware log](hardware-log.md).

The H723 bare run `20261214-153513-cee521a` passed all five cases. App-only
DFU matched `357334493035`. CDC returned on COM10 with the expected normal
image, the saved factory layout and settings, and disarm. The idle and traffic
clock checks each accepted 220 samples with zero timeouts. Linux discovery
verified `/dev/drivelink/13003b000251353036343835` and agent alias
`h723-36343835`. Agent `info` and `status` matched the UID and disarmed state.
The board returned to COM10 with the same verified normal build and settings.
See the [hardware log](hardware-log.md).

The same-commit parallel gate passed on `cee521aa`. S3 run
`20261214-154629-cee521a` passed 27 cases and H723 run
`20261214-154757-cee521a` passed five, with 466 seconds of overlap. Both
reports verified independent restoration of normal firmware, saved layout
and settings, and disarm.

| Deferred check | When | Pass evidence |
|---|---|---|
| Private two-board dispatch | After the companion workflow reaches private `main` and the H723 inventory is verified. | The private summary accounts for both boards and the staged reports name the same tested SHA. The normal app and saved configuration are verified restored on both boards. |
| H723 interrupted app write | Next H723 bench session, with per-run approval, the board unloaded and pinless, and the H723 lock held. | Flash a startup-test image so a runner run must reflash `normal`, stop the runner during `flash-app`, and power-cycle the board. The loader holds at 2 blinks with no USB and never starts a partial image. `hil.py recover` stops with the K1 guidance and keeps the record. After K1, it flashes over the UID's DFU serial, verifies the normal image, saved layout and settings, and disarm, and clears the record. |
| H723 CDC that does not answer | Same session. First confirm which startup-test image (`hang`, `starve` or `tim5-stall`) keeps USB enumerated without answering. | Under a recovery record that names a write, `hil.py recover` stops with the "enumerates but does not answer" guidance and keeps the record. K1, or BOOT0 with NRST, then lets it restore and verify as above. If every image ends in a loader hold instead, record that and close the check. |
| H723 fixture-timed checks from M7 | Closed in M10b under per-run approval. Keep M7 startup and flash follow-ups in their existing M9 gates. | Run `20261216-134137-3fa183a` passed all nine corrected cases from a clean checkout, with board restoration and disarm verified. |

The operator deferred the [M4b2 devkit-pair smoke](#m4b2-aux-link-v3-on-the-devkit-pair)
to HIL Phase E. The matching S3 aux devkit and approved setup remain prerequisites.

## M9a H723 loader and OTA

Ran on the WeAct on 2026-12-15 ([hardware log](hardware-log.md)): adoption,
install and confirm, rollback, the interrupted upload, the cut during a
rollback and DFU recovery passed. Still open, unloaded and pinless, with the
[M9a bench steps](../docs/bench.md#m9a-loader-and-ota):

- **Install power cuts:** one during the backup and one during the
  internal programming, each resuming the install pattern at the next boot
  and ending on the new image, pending confirmation. The hand-timed cut on
  2026-12-15 ended on the new image, but the next boot showed no install
  pattern, so it may have landed after the copy. M9c covers the resume
  with NRST at measured offsets
  ([M9c](#m9c-fixture-driven-h723-recovery)); a real power cut stays manual.
- **Loader checks only the bench shows:** reads with the ECC guard on, the
  hardware CRC (a software fallback would only cost time), erase timing
  with the IWDG refreshed, the DWT cycle counter on the M7, and the NOR at
  21.3 MHz on HSI.
- **M7 leftovers:** loader 3-fault and 3-hang holds (M9c
  `startup_hold`), standalone BOOT0
  recovery, `late-start` and `tim5-stall`, NOR scratch-erase reset, NCS,
  WP# and HOLD#, littlefs compaction.

Deferred: the second flash variant (needs a board with the other part),
blank-NOR first format (wipes the saved layout; ask first), a hardware-IWDG
boot (needs an option-byte change; ask first).

## M9b H723 package and bench tools over OTA

Ran on the WeAct on 2026-12-15 ([hardware log](hardware-log.md)): the
Windows package, `bench_fw` over OTA and `--dfu`, and the HIL run over OTA
passed. A 229 KB app took 18.4 s from the end of the upload to the CLI's
confirm, inside the 30 s reconnect window. Still open, with the
[M9b bench steps](../docs/bench.md#m9b-package-and-bench-tools-over-ota):

- **Reconnect window at capacity:** an app near the 896 KiB capacity
  installs and confirms inside the CLI's 30 s reconnect window, or the time
  is recorded for a follow-up (the loader backs up the old app and then programs the new one).
- **Recover while pending:** with a recovery record present, `hil.py recover`
  refuses while the board waits for confirmation; after an upload that
  fails partway, recover restores over OTA in the slot the board reports
  confirmed.

## M9c fixture-driven H723 recovery

Ran on 2026-12-15 at 09bde7b, all pass ([hardware log](hardware-log.md)).
The review fixes added two checks that have not run on the bench yet:
**pending a rerun of `hil.py run --board h723 --suite recovery`** for the
erased-hold window edge and the `hang` retry time below. The [M9c bench steps](../docs/bench.md#m9c-fixture-driven-recovery)
need the WeAct NRST on Pico `GP22` with a 4.7–10 kΩ pull-up to the WeAct
3V3, PE3 on `GP26` through 330 Ω, a common GND, the fixture reflashed to
Protocol v3 and the `[boards.h723.fixture]` binding. Unloaded and pinless.

- **HIL-H723-FIXTURE-QUAL:** an NRST pulse resets the uptime, the LED trace
  decodes as the heartbeat, the line is released, and a Pico reboot leaves
  the H723 running (the pull-up holds NRST).
- **HIL-H723-INSTALL-RESET:** NRST at 15, 50 and 85 % of a calibrated
  install; each next boot shows the install pattern again, reports
  `OtaLoaderResumed`, and runs B pending confirmation.
- **HIL-H723-UNCONFIRMED-ROLLBACK:** one NRST after a `--no-confirm` upload
  rolls back to A, confirmed, in its earlier slot.
- **HIL-H723-ROLLBACK-RESET:** a second NRST at 20 and 65 % of the rollback
  pattern; the rollback resumes and ends on A.
- **HIL-H723-ERASED-HOLD:** erased app, NRST, 2 blinks and no CDC; two NRSTs
  0.8 s apart (after the 0.5 s window) leave it holding on 2 blinks with no
  ROM DFU device (pending rerun); a double NRST 0.2 s apart reaches ROM DFU
  and DFU restores A.
- **HIL-H723-STARTUP-HOLD:** the `fault` and `hang` images hold at 7 and 8
  blinks after three failed starts; one NRST shows the window and holds
  again, for `hang` at least 8 s after the window (three ~4 s watchdog
  starts; pending rerun); a double NRST reaches ROM DFU and DFU restores A.
- **HIL-H723-INSTALL-TIME:** an app padded near the 896 KiB capacity; the
  install and confirm time against the CLI's 30 s reconnect window
  (replaces the M9b capacity item once recorded).

Still by hand after M9c: a real USB power cut during an install, standalone
BOOT0 recovery, the K1 hold into ROM DFU, and the M9a loader checks only the
bench shows.

## H723 loader and app pairing (boot ABI 1)

Deferred: not run on the bench yet. Unloaded and pinless; each flash needs
the user's per-run approval
([pairing](../firmware/targets/stm32h723/README.md#loader-and-app-pairing)).
The WeAct's current loader predates the descriptor, so the first step is the
full flash it needs anyway.

- **Refusal over DFU:** with a loader from before boot ABI 1 on the board,
  `bench_fw.py h723 --app-only --via-port COM10 --dfu` reads `0x08000400`
  over ROM DFU, refuses with "no loader descriptor", writes nothing, and
  leaves the board in ROM DFU. The read must not take the board out of ROM
  DFU, so `bench_fw.py h723 --erase` then flashes both images without K1.
- **Pairing accepted:** after that full flash, the same app-only command
  reads boot ABI 1, writes the app, and the board runs the heartbeat.
- **App hold:** with a pre-ABI-1 loader written over DFU
  (`--loader-only --erase`, a build from before this change), a new app
  written app-only by `STM32_Programmer_CLI` holds on 15 blinks for at least
  30 s without a reset or the 8-blink hold, and K1 for 2 s reaches ROM DFU.
  A full flash restores the board.
## M10a H723 bare pin cases

Ran on 2026-12-16, both pass at `d45a257` and `fe0b43d` under per-run
approval ([hardware log](hardware-log.md)); they qualified the H723's standing
pin approval (D-55, [bench.md](../docs/bench.md#hil-pin-approval)). The WeAct
was unloaded, disarmed, drive supply off, with the roles PB0, PC0, PB1, PC1,
PE9, PA0, PA1, PB5, PB10 and PA2 checked physically unconnected. Signals only;
M10b measures the pins.

- **HIL-H723-MOTOR:** `actuator.pwm_dir` and `feedback.quadrature` on timer
  pins with a cascade controller (motor_smoke `--no-motor`): forced while
  disarmed, released by ARM at zero duty, the duty cap holds both ways, the
  watchdog forces it, and the pulled-up count stays 0. The layout is restored.
- **HIL-H723-SHARED:** two PWM+DIR outputs on one timer, a servo on TIM1
  (MOE) in `hold_park` and an encoder on TIM2 start; both outputs are forced
  while disarmed and released by ARM, the servo holds 1500 µs and follows a
  command, and DISARM forces both again. SET refuses another frequency on the
  shared timer (`FrequencyConflict`), a PWM on the encoder's timer
  (`UnitBusy`) and TIM5 (`InvalidUnit`). The layout is restored.

## M10b H723 measured fixture harness

The [hardware log](hardware-log.md) records initial fixture, bare, and recovery
qualification passes on a dirty `b18d31f2` checkout. The corrected suite passed
from clean commit `3fa183a9` in run `20261216-134137-3fa183a`. Run it under
per-run approval with `python tools/hil.py run --board h723 --suite fixture
--confirm-pins` using the six `330 Ω` signal connections in
[bench.md](../docs/bench.md) and the separate unconnected bare `dir_b`.

- **M10B-PICO:** Fixture Protocol v4 `SELF_QUAL` (`CAP_H723_SIGNALS` advertised).
- **M10B-PWM:** `actuator.pwm_dir` (`PD14`/`PC2`, `TIM4`) at `5 / 20 / 100 kHz` × `0.25 / 0.50 / 0.75 / -0.50` (frequency within 1%, duty within one percentage point, both DIR polarities).
- **M10B-SERVO:** `actuator.servo_pwm` (`PA3`, `TIM15` advanced/MOE, D-158) at `50 / 100 / 333 Hz` × `1000 / 1500 / 2000 µs`, `stop_pwm` idle low, and `hold_park` (`1500 µs`).
- **M10B-SHARED-FORCE:** Shared `TIM4` (`PD14`/`PD15`): simultaneous distinct `actuator.pwm_dir` duties (`0.25`/`0.75`), plus two `actuator.servo_pwm` where `release` forces one channel low via masked `CCMRx` force (D-67) while its sibling keeps pulsing.
- **M10B-REVERSAL:** Sustained `5 kHz` PWM in both directions around each DIR transition, with no DIR edge while PWM is high and at least one full low period before each flip.
- **M10B-DISARM:** Sustained `5 kHz` PWM up to the command bracket, then low within `10 ms` and at least `200 ms` quiet.
- **M10B-WATCHDOG:** Sustained `5 kHz` PWM until shutdown. The full stimulus-to-safe bracket lies in `[98, 115] ms`, with `last_disarm_reason == 2` and no later edges.
- **M10B-ENCODER:** Exact TIM1 counts across `±70,000` rollover, at `500 kHz`, and with invert. The same chopped `1 MHz` input counts with the filter off and is rejected at `1000 ns`, while clean `1 MHz` input still counts. The capped filter warns once, rejects `800 kHz`, and passes `250 kHz` (D-156).
- **M10B-CROSS-CLOCK:** Simultaneous `25 kHz` PWM and `50 Hz / 1500 µs` servo. Over at least 60 s, H723 `TIME_PING` elapsed time agrees with Pico `GET_CLOCK` within 0.5% including transport uncertainty, and Pico agrees with the host within 0.5%.
- **Pending:** Repeat the H723 fixture suite on the merge with the corrected
  M10a decoder filter (D-156) after per-run approval. The clean M10b pass
  predates that merge. Verify both encoder controls and board restoration
  as part of the nine-case run.
- **Pending:** S3 (`5B5E053328`) + H723 coexistence check (`python tools/hil.py run --suite fixture` once S3 is reconnected).

## M11 H723 buses with the S3 aux

Session B of [M11](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m11.md) completed on 2026-12-16/17
under per-run approval (wired harness, D-74), with the wiring and commands in
[bench.md](../docs/bench.md#m11-h723-main-with-the-s3-aux) and evidence archived
in `C:\hil\state\m11-bench-20261217\` ([hardware log](hardware-log.md)):

- **M11-BARE (B1): PASS.** `aux_hil_bench.py --main h723 --case bare` passed
  SPI and I2C bare layouts, `LinkDown`, 2 kHz overload raise/clear, `imu.bno055`
  `InitFailed` (ARM refused), and `GpioConflict` on `bus.i2c`'s pins.
- **M11-SPI (B3): PASS (device checks).** `aux-spi` (`a8c7a356`) on COM5 at
  10 MHz on the 1 kHz loop: `steady` (10,000 clean exchanges, 0 lost, 0
  overruns), `reset` and `reject` passed; `hello`, `link-loss` and `watchdog`
  passed all device checks (`device_checks_complete: true`; `wave.json`
  waveform evidence pending no scope). Aux stacks kept at least 3,788 B
  (`link`) and 1,916 B (`stats`) free.
- **M11-I2C (B4): PASS (device checks).** Stock 400 kHz `aux-i2c` (`90841529`)
  at 400 kHz on the 100 Hz loop: `steady` (10,030 clean, 0 lost, 0 overruns),
  `reset` and `reject` passed; `hello` and `i2c-abort` (469 aborts, 0 clears,
  0 reopens, recovered cyclic) passed all device checks (`wave.json` pending).
  `aux-i2c` 100 kHz (`6b432819`) `steady` on the 50 Hz loop passed (10,012
  clean, 0 lost, 0 overruns).
- **M11-HEADROOM (B5): PASS.** Full bus layout (`bus.spi`, `bus.i2c`, two
  `link.aux` nodes, aux servo/motor/encoder/PID): min free stack 2,032 B
  (`main`, 244 B below the M7c minimum and above the 1 KiB floor);
  heap 73,544 → 44,136 B free
  (-29,408 B, within the ~35 KB estimate). Measuring the I2C call-to-START time
  against the 5 µs `kI2cCallToRequestUs` estimate stays open for a scope pass.
- **M11-RESTORE (B6): PASS.** H723 verified on confirmed normal `b4b7243e`
  (`4f27ca0b687d4dec`, slot 0), saved 1000/100 Hz loops-only layout, disarmed;
  COM5 restored to production `aux-spi`.
- **Deferred: BNO055 reads on the H723.** See the
  [shared I2C criteria](#shared-bno055-and-aux-i2c-bus-153) and F6 for
  calibration and SAVE/reboot persistence.
- **S3 BNO055 adapter regression: PASS (I1 B0, 2026-12-20).** Both
  `test_imu_mock` and `test_imu_missing_sensor` passed on the main S3 (`COM3`,
  run `20261220-034658-7e0c7bf`, `7e0c7bf`, normal `064cb765292e1863`, slot 0)
  with the normal image and saved layout restored disarmed.
- **Deferred: oscilloscope/logic-analyzer waveforms (`wave.json`).** No scope
  was attached during M11 Session B; `hello`, `link-loss`, `watchdog` and
  `i2c-abort` passed all device checks (`device_checks_complete: true`) and
  can be reviewed offline with scope captures in a future instrument session.
- **Deferred to HIL Phase E: H723 aux bus fault injection.** Run on the M11
  harness with per-run approval using the
  [M11 bench cases](../docs/bench.md#m11-h723-main-with-the-s3-aux).
  - `sda-held`: SDA held low causes `BusFault` and a `BusRecovered` record
    with the SDA low mask. A clear attempt takes at most 1 ms, issues no
    more than nine SCL pulses and shows no STOP while SDA is held.
  - `sda-release`: releasing SDA during clear yields one to nine SCL pulses
    and a STOP, with both lines released in the recovery record and the
    clear attempt taking at most 1 ms.
  - `scl-held`: SCL held low causes `BusFault` and a `BusRecovered` record
    with the SCL low mask. A clear attempt takes at most 1 ms and shows
    neither clear pulses nor STOP while SCL is held.
  - For all three held-line cases, confirm that the controller reopens,
    cyclic traffic resumes and `BusFault` clears after release.
  - `request-cut`: run on SPI and I2C. With only the request path cut,
    verify `LinkLost` disarms the H723, the aux falls back within the
    waveform limits enforced by `aux_hil_bench.py`, and cyclic traffic
    resumes disarmed after reconnection. On SPI, confirm stale replies
    can still arrive on MISO during the cut.
- **Deferred to HIL Phase E: H723 bus teardown and restart regression.**
  On the review-fix image, run the bare SPI and I2C cases before wiring.
  Verify that removing `bus.spi` returns its CS pins to high impedance
  and that I2C switches to open-drain AF before enabling the unit on
  startup and after recovery. Repeat the steady cases on the qualified
  harness with per-run approval and record the new driver counters. With
  instruments available, record the SPI RX-drain error path's EOT interrupt
  duration and confirm the following exchange completes within its loop budget.


## M14 H723 UART host link

Part 2 of [M14](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m14.md) completed on 2026-12-17 under
per-run approval with the wiring and commands in
[bench.md](../docs/bench.md#m14-h723-uart-host-link) (H723 PD8/PD9 jumpered
to main S3 GPIO43/44, CH343 on COM3, S3 `EN` held low by Pico 2 on COM11,
H723 unloaded with motor and driver supply off) and evidence archived in
`C:\hil\state\m14-bench-20261217\` ([hardware log](hardware-log.md)):

- **M14-B2 transport trial: PASS.** Unconfirmed USB→UART switch timed out
  after 120 s (`NotReachable`), reverted to USB (`COM10`) with
  `core.LinkReverted` (`source 4, code 10, count 1`) and cleared the pending
  change; confirmed switch (`link_probe --transport uart --follow
  serial://COM3`) succeeded (`Confirmed`) with `RUNNING_TRANSPORT =
  NEXT_TRANSPORT = uart`, `TRIAL 0`.
- **M14-B3 UART smoke and time sync: PASS (CH343).** `GET_INFO` reported
  `link_transport 1` (`uart`). `time_smoke.py` passed both runs with `0`
  timeouts (`220/220` pings, `100%`), `drift_valid true` and `0` device
  overruns: idle `94.18 µs` p95 residual (`≤ 100 µs`, `11.77 µs` change),
  traffic `206.51 µs` p95 residual (`47.93 µs` change, within the Windows
  CH343 `2000 µs` gate; the `≤ 100 µs` loaded F8 gate stays with the
  deferred Pi GPIO UART check below).
- **M14-B4 UART rates: PASS.** Every rate `115200, 230400, 460800, 1000000,
  1500000, 2000000, 3000000` confirmed on PD8/PD9 and survived a reboot;
  returned to `921600`; an unconfirmed `115200` trial reverted to `921600`
  within 30 s.
- **M14-B5 OTA over UART: PASS.** `ota_smoke.py` over `COM3` (`76894409`
  baseline ↔ `startup-variant` candidate) passed duplicate/conflict/gap/
  wrong-board/hash checks, partial reset, upload-only/abort, confirmed
  candidate, `--no-confirm` rollback over QSPI NOR, NVS preservation and
  baseline restoration while staying on UART.
- **M14-B6 K1 recovery: PASS.** K1 at reset released within 1.5 s ran USB
  CDC recovery with the 2 Hz `LinkRecovery` LED; unconfirmed, the board
  returned to UART after 120 s (`TRIAL 0`); confirmed on USB, USB became the
  confirmed link (`RUNNING_TRANSPORT = NEXT_TRANSPORT = usb_cdc`, `TRIAL 0`).
- **M14-B7 headroom on UART: PASS (after fix `76894409`).** Initial run on
  `c72a5cba` caught `main` stack at `840 B` free (from a ~2.2 KB
  `LayoutState` temporary on the stack in `hwcaps::checkInstance()`); making
  `kEmptyState` `static constexpr` in `.rodata` (`76894409`) raised `main`
  to `1,976 B` free (all 9 tasks `≥ 1,976 B > 1 KiB`), heap `68,848 B` free
  (beside M11's `73,544 B` baseline / `44,136 B` full-bus).
- **M14-B8 restore: PASS.** H723 verified on confirmed USB (`COM10`), normal
  `0.3.2+g7689440` (`2bbc0df490f219af`, slot 1), saved `1000/100 Hz`
  loops-only layout, disarmed; Pico 2 released S3 `EN` (`lines_state 0`) and
  the main S3 booted and answered at `921600` baud on `COM3` (currently on
  older `v12` firmware); jumpers removed and `[boards.h723.uart_link]`
  removed from `C:\hil\bench.local.toml`.
- **Deferred: the H723 on the Pi's GPIO UART.** No Pi is on this bench. Run
  with the [Pi UART checks](#pi-uart-agent-and-published-packages): switch the
  H723 to UART over USB, wire Pi pin 8 to PD9, pin 10 to PD8 and GND, then
  `sudo python3 host/test/deploy_check.py --debs <dir> --phase install
  --endpoint serial:///dev/ttyAMA0 --expect-transport uart`, and the
  [F8 clock stability](#clock-stability-on-gpio-uart-f8) runs on
  `/dev/serial0`. Pass: every deploy phase prints PASS with `link uart`, and
  both F8 runs meet the F8 criteria (`≥ 95%` pings, mature drift fit,
  `≤ 100 µs` p95 residual idle and with traffic).


## Aux controller 9a (STM32 platform & F411 skeleton)

Part 2 of [Phase 9a](aux_controller/phase-9a.md) completed on 2026-12-19/20
on `desk-1` (evidence in `C:\hil\state\aux-9a-bench-20261219\` and HIL runs
`20261219-173236-baccebb` / `20261219-183951-8155b12`; see the
[hardware log](hardware-log.md)):

- **9a-B0 H723 regression: PASS (bare + M7a + M7c).** `bench_fw.py h723`
  flashed `baccebbc` (`ec10135beb1f424f`) and post-fix `8155b122`
  (`30c73754be256ddf`). Bare HIL passed all 6 H723-specific tests on the first
  attempt (`test_h723_cdc`, `test_h723_time[idle]` `80.3 µs` p95,
  `test_h723_time[traffic]` `84.9 µs` p95 / `0` overruns, `test_h723_stack`
  min `main` `1,872 B`, `test_h723_motor_no_motor`, `test_h723_shared_timer`).
  M7a physical USB unplug/replug (`smoke_h723_cdc.py --reconnect
  --leave-partial`) reconnected in `11.099 s` with `0` unexpected frames
  (`204.0 µs` median, `387 µs` p95). M7c USB disable/re-enable disarmed cleanly
  with `core.UsbLinkLost` (`source 4, code 264`), `last_disarm_reason 2`,
  continuous `timestamp_us` (no reset). Post-fix `test_h723_cdc` at `8155b122`
  passed and restored `1000/100 Hz` loops-only disarmed.
- **9a-B1 F411 Black Pill skeleton: PASS (after two bench fixes).** Confirmed
  25 MHz HSE ROM DFU (`0x0431`, `USB1`) and `dfuSerial(uid)` on F411 silicon
  (`4a0026000c51343530373435` -> `355A377A3534`). Initial `baccebbc` image
  faulted in USB descriptor handling (`CFSR=0x00008200`, `BFAR=0x00310035`)
  because the 35-char F411 product string overflowed the 32-char UTF-16LE
  buffer in `usb_descriptors.cpp` into adjacent `UsbCdc* owner`; fixed in
  `8155b122` (63-char bounds-checked helper + native tests + DTR identity-line
  resend + Windows F4 shim `#undef ERROR`). The `hang` test then revealed that
  F4 ROM DFU leaves `IWDG->PR=/256` with `PVU=1` across `Go`, causing boot #1
  to take `21.46 s` instead of `1.35 s`; draining `PVU`/`RVU` in
  `stm32_iwdg::start()` (`bced5f87`) brought boot #1 to `4.34 s` (`1.34 s`
  after heartbeat #3, matching boots #2–#3 at `4.35 s`). Normal `bced5f87`
  image (`81222ba8d63bcba9`) restored and verified past `8 s` (`heap_free
  40112`, min stack `console 1380 B`, all tasks `> 1 KiB`), 1 Hz `PC13` LED
  blink and USB replug (`1.59 s`) verified.
- **Deferred: H723 measured fixture & recovery regression (`test_h723_fixture`,
  `test_h723_recovery`) and post-#318 `test_conformance_pinless`.** The Pico 2
  fixture was absent during B0 (and is currently on `debugprobe` firmware), and
  `aux_controller-phase-9a` branched before PR #318 (`f94d6057`) merged into
  `main`. Run `python tools/hil.py run --board h723 --suite bare` and the
  `fixture`/`recovery` suites once the Pico 2 is back on HIL fixture firmware
  and the branch is merged onto `main` (pass criteria: all H723 bare,
  conformance, fixture and recovery tests pass and restore normal confirmed
  firmware disarmed).

## Aux controller 9b (shared runtime & seam Hal)

Part 2 of [Phase 9b](aux_controller/phase-9b.md) ran on 2026-12-20 on `desk-1`
using the WeAct H723 (`COM10`, `872925d5a34551d0`) and the S3 on `COM3`
(`5B5E053328`) temporarily flashed as the S3 aux (evidence in
`C:\hil\state\aux-9b-bench-20261220\`; see [hardware log](hardware-log.md)):

- **9b-B0 bare: PASS.** `aux_hil_bench.py --main h723 --case bare` on the
  disconnected H723 passed `bus.spi` (`[2977, 0, 17, 49]`, `core_loop_0`
  `3116 B`), `bus.i2c` (`[1212, 0, 49, 77]`, `core_loop_1` `2964 B`), and
  missing `imu.bno055` (`InitFailed`, ARM refused); min free stack `1976 B`
  (`main`), layout restored.
- **9b-B0 steady & I2C transitions: PASS.**
  - SPI (`e19b9de3`, 10 MHz / 1 kHz): `cyc_good=22106`, `crc=0`, `mbx_good=10`,
    `trips=0`, `max_service_us=57`, `dma_err=0`, `link=3724 B`, `stats=1772 B`.
  - I2C 400 kHz (`18aab5d8`, 100 Hz): `cyc_good=10929`, `crc=0`, `mbx_good=9`,
    `trips=0`, `leftover=0`, `start_fallback=0`, `max_service_us=25`,
    `link=3836 B`, `stats=1764 B`.
  - I2C 100 kHz (`e2d3a94e`, 50 Hz): `cyc_good=10493`, `crc=0`, `mbx_good=9`,
    `trips=0`, `leftover=0`, `start_fallback=0`, `max_service_us=25`,
    `link=3964 B`, `stats=1732 B`.
  - I2C 100 kHz `hello` (`max_run_us=8861`, device checks complete, waveform
    pending without scope) and `reset` (2/2 records, `dropped=0`,
    `max_run_us=8857`, `record_tick_us=2645`, `-6216 µs` vs baseline).
- **9b-B1 closed-loop (disarmed): PASS.** Both SPI (`e19b9de3`) and I2C
  100 kHz (`e2d3a94e`) passed all device checks at `4096` and `3072 B` loop
  stacks (`0` missed ticks, `0` timer errors, `0` CRC, `duty=0.0`,
  `waiting=True`, `params_pending=False`; SPI `core_loop_0` `3116`/`2092 B`,
  I2C `core_loop_1` `2924`/`1900 B`, `link` `≥ 3676 B`, `stats` `≥ 1732 B`),
  and the user confirmed with a meter that `PD0/GPIO1`, `PD1/GPIO2`,
  `PE7/GPIO6` and `PE8/GPIO7` all read low after channel close. (Cumulative
  across layout reboots, I2C 100 kHz `closed-4096` recorded `leftover=2` and
  `closed-3072` recorded `busy_timeouts=1`, `leftover=5`.)
- **Deferred (by user decision / equipment):**
  - `reset` on SPI (and its `hello` baseline), plus `link-loss` and `watchdog`
    on SPI and I2C (deferred during 9b bench session; run with
    `aux_hil_bench.py --main h723` interactively on the M11 harness).
  - B1 `motor` on `--main h723` (no motor/driver/encoder on hand; run with
    measured `--motor-settings` during Phase 12 powered acceptance).
  - Main S3 `bare-bench` selected by `hil.py affected origin/main` (`COM3` was
    repurposed as aux during this session; run once `COM3` is back on normal
    firmware with bare harness verified unconnected).
  - `[boards.aux.motor_roles]` remains to be added permanently to
    `C:\hil\bench.local.toml` once the motor/encoder harness stays wired.

## Aux controller 9c (F411 on SPI)

Part 2 of [Phase 9c](aux_controller/phase-9c.md) ran on 2026-12-20 on `desk-1`
with the WeAct H723 (`COM10`, `13003b000251353036343835`) and the WeAct Black
Pill F411 (`COM13`, `4a0026000c51343530373435`, DFU `355A377A3534`, evidence in
`C:\hil\state\aux-9c-bench-20261220\`; see [hardware log](hardware-log.md)):

- **9c-B0 build, DFU flash & bare console: PASS.** `validate.py --only aux-f411`
  passed on Windows (`d9a7fd73`, 24 s, zero warnings). Flashed over ROM DFU
  (`USB1`, `355A377A3534`) with H723 aux buses idle. `COM13` reported identity,
  boot (`blackpill-spi`, `node_id=0x00`, `link=started`), and idle 1 kHz stats
  (`heap_free=28624`, min stack `console=1236 B`, `link=5836 B`, `stats=3336 B`,
  all tasks `> 1 KiB`). Step 0's unchecked ST datasheet/RM0383/AN2606 facts
  were verified against ST documentation.
- **9c-B1 bare: PASS** (after merging `origin/main` `916c3791` for `imu.i2c`
  in `568eca67`). `aux_hil_bench.py --main h723 --case bare` passed `bus.spi`
  (`[2933, 0, 17, 36]`, `core_loop_0` `3216 B`), `bus.i2c` (`[1179, 0, 47, 78]`,
  `core_loop_1` `2964 B`), and missing `imu.i2c` (`InitFailed`, ARM refused);
  min free stack `1940 B` (`diag`), layout restored disarmed.
- **9c-B2 SPI raw I/O (10 MHz / 1 kHz): PASS (after bench fixes `85854278`).**
  Initial bring-up exposed jumper-wire ringing on `PB12` (NSS) tripping `EXTI12`
  mid-frame and `Speed::High` edge ringing on `PB12–PB15`, plus `hwcaps` board
  ID 5 needing the branch's H723 image. Fixed in `85854278` (same-level EXTI
  glitch immunity in `spi_v1_slave/src/slave.cpp` + native test, and
  `Speed::Medium` on H723 SPI master and F411 MISO; follow-up issue
  [#333](https://github.com/drivelinkorg/drivelink_v2/issues/333) opened for
  host-configurable SPI drive speed). After OTA on H723 and DFU on F411:
  - `steady`: **PASS** (`good_delta=10100`, `lost_delta=0`, `transfers=34618`,
    `nss_falls=34618`, `crc=0`, `not_armed=0`, `rx_overrun=0`, `dma_err=0`,
    `spi_err=0`, H723 `overruns=0` / `max_us=69`, F411 stacks `link=4228 B`,
    `stats=3340 B`).
  - `hello`: **PASS (device checks)** (`device_checks_complete: true`,
    `max_run_us=66`, `not_armed=0`, `wave.json` pending without scope).
  - `reset`: **PASS** (2/2 `AuxReset` records, `records_dropped=0`, three
    distinct D-13 session IDs `23124 → 11516 → 38429`, `record_tick_us=29`,
    `-37 µs` vs baseline, `crc=0`, CDC console reopened cleanly).
  - `watchdog` and `link-loss`: **PASS (device checks)** (`device_checks_complete:
    true`, F411 watchdog trip & latch verified, explicit re-arm cleared latch,
    `LinkLost` disarmed H723, recovered cyclic, `not_armed=0`, `rx_overrun=0`,
    `dma_err=0`, `spi_err=0`, `wave.json` pending without scope).
- **9c-B3 closed-loop (disarmed, 4096 B): PASS (accepted by user).** Initial
  gain ack, live reconfigure (`500 → 1000 Hz`, `telemetry 0 → 1`, `vel.kp=0.25`),
  disarmed state (`duty=0.0`, `waiting=True`, `params_pending=False`,
  `state_age_us=1995`), F411 1 kHz control timer (`ticks` `6264 → 11264`,
  `missed=0`, `timer_errors=0`, `max_lateness_us=387`), and F411 driver
  (`not_armed=0`, `rx_overrun=0`, `dma_err=0`, `spi_err=0`, `link=4228 B`,
  `stats=3308 B`) all passed with H723 `overruns=0` and layout restored
  disarmed; the 12 s `telemetry=1` steady window had `24/12800` (`0.18%`)
  jumper-wire CRC losses (`+4/5000` on F411 RX) accepted by the user.
- **Board state:** H723 (`COM10`) restored to disarmed `1000/100 Hz` loops-only
  layout on `85854278` (confirmed slot 0); F411 (`COM13`) left on `85854278`
  SPI aux image; `C:\hil\bench.local.toml` reverted to its pre-run state.
- **Deferred to Phase 12 (D-16):** `reject` and `request-cut` on the F411 over
  SPI (with RP2350 fixture captures), `wave.json` scope captures for `hello` /
  `watchdog` / `link-loss`, and `motor` (no motor on hand; powered closed-loop
  acceptance).

## X4 board seams (PR #332)

Part 2 of [X4](code_duplication/phase-x4.md) ran on 2026-12-20–21 on `desk-1`
at clean `1e2420bf` (after merging #331 `dc859c51` into `claude/nifty-euler-892q1a`;
see [hardware log](hardware-log.md)):

- **B0 image sizes:** completed in Part 1 (all 8 images measured; none grew).
- **B1 ESP32-S3 bare: PASS.**
  - `bare-bench --generic` (`20261220-191344-1e2420b`): 48 pass, 2 deferred
    (`test_ota_bench`), 1 transient fail (`test_motor_mock_stall`: host/CH343
    scheduling delay on `fault_overruns`; no X4 blocking/affinity change).
    All 22 `normal` (`r8-xip`) and 22 `generic` bare cases passed on attempt 1
    (min free stack: `normal` `1488 B`, `bench` `1552 B`, `generic` `1564 B`).
  - `test_motor_mock_stall` rerun (`20261220-195230-1e2420b`): **PASS** (1/1, 0
    reruns).
  - `HIL-OTA` (`20261220-195532-1e2420b`, explicit `build_ota_r8-xip`): **PASS**
    (1/1, 0 reruns). Restore verified (`normal` slot `0`, disarmed, `bench-crash`
    refused).
- **B2 H723 bare & recovery: PASS.**
  - `bare` (`20261220-190126-1e2420b`): **PASS** (7/7, 0 reruns, min free stack
    `1872 B`).
  - `recovery` (`20261220-192550-1e2420b`, after fixing `NRST` pull-up wiring):
    **PASS** (5/5, 0 reruns: `fixture_qual`, `install_reset[early/middle/late]`,
    `unconfirmed_rollback`). Restore verified (`normal` slot `1`, disarmed,
    `bench-crash` refused).
- **B3 H723 + S3 aux (`COM5`, `5B5E080134`): `bare` & `steady` PASS; `closed-loop` deferred.**
  - `bare` (`C:/hil/state/x4-bench-20261221/bare/report.json`): **PASS** (SPI
    `[5190,0,18,50]`, I2C `[1641,0,46,77]`, missing `imu.i2c` `InitFailed`, min
    stack `1976 B`).
  - `steady` SPI 10 MHz (`10200` good, `0` lost, loop `34/67 µs`), I2C 400 kHz
    (`10010` good, `0` lost, loop `826/2334 µs`), I2C 100 kHz (`10016` good, `0`
    lost, loop `3007/8848 µs`): **PASS** (`0` overruns/errors/CRC).
  - Note: `COM5` was unplugged before `build/spi` could be restored (left on
    `build/i2c_100khz`).
- **B4 H723 + F411 aux (`COM13`, SPI 10 MHz): `bare`, `steady`, `hello`, `reset` PASS; `closed-loop` deferred.**
  - `steady` (`C:/hil/state/x4-bench-20261221/b4-spi-steady/report.json`): **PASS**
    (`10300` good, `0` lost, loop `33/93 µs`, `transfers=nss_falls=36288`, `0`
    `not_armed`/`rx_overrun`/`dma_err`/`spi_err`/`crc`).
  - `hello` (`C:/hil/state/x4-bench-20261221/b4-spi-hello/report.json`): **PASS
    (device checks)** (`max_run_us=66`, `0` errors; `wave.json` pending without
    scope).
  - `reset` (`C:/hil/state/x4-bench-20261221/b4-spi-reset/report.json`): **PASS**
    (`3/3` `AuxReset` records, `0` dropped, `record_tick_us=29`, `-37 µs` vs
    baseline, `epoch=4`, `0` errors).
- **Deferred (with pass criteria):**
  - B3 `closed-loop` on H723 + S3 aux (SPI 10 MHz & I2C 100 kHz at `4096` and
    `3072` B): wire `PD0/PD1/PE7/PE8 ↔ GPIO1/2/6/7`, declare
    `[boards.aux.motor_roles]`, pass [Phase 8c criteria](#closed-loop-disarmed-follow-up-phase-8c)
    (`> 1 KiB` free, `0` misses/timer_err/CRC) plus meter check low.
  - B4 `closed-loop` on H723 + F411 aux (SPI 10 MHz at `4096` B): wire
    `PD0/PD1/PE7/PE8 ↔ PA6/PA5/PB6/PB7` with `10 kΩ` pull-downs, declare
    `[boards.aux.motor_roles]`, pass `aux_hil_bench.py --main h723 --transport spi --case closed-loop --stack-bytes 4096`
    (`0` misses/timer_err/driver errors) plus meter check low.
  - `wave.json` scope capture for B4 `hello` (no scope on hand).
  - Reflash S3 aux devkit `COM5` (`5B5E080134`) from `build/i2c_100khz` back to
    production `aux-spi` on next connection.

## Aux controller 9d (F411 on I2C, two aux on one bus)

Part 2 of [Phase 9d](aux_controller/phase-9d.md) ran on 2026-12-21 on `desk-1`
at `bf45306b` (after merging `origin/main` `000fc08f`) with H723 (`COM10`,
`90d47dc6efe7ed37`), F411 (`COM13`, `355A377A3534`), and S3 aux (`COM5`,
`5B5E080134`, `i2c` 400 kHz `c5c22ba2`); evidence in
`C:\hil\state\aux-9d-bench-20261221\` ([hardware log](hardware-log.md)):

- **9d-B0 build, DFU flash & bare console: PASS.** `validate.py --only aux-f411`
  passed on Windows (`bf45306b`, 27 s, all 4 images, zero warnings). Flashed
  `i2c` (400 kHz, `ea151f6d6f067281`) over ROM DFU (`USB1`). `COM13` reported
  `transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000 link=started`,
  `heap_free=28624`, min stack `console=1228 B`, `link=5860 B`, `stats=3772 B`.
- **9d-B1 bare:** H723 harness was already wired; `bare` was already passed on
  the same H723 image (`90d47dc6efe7ed37`) during X4 B3/B4
  (`C:/hil/state/x4-bench-20261221/bare/report.json`).
- **9d-B2 F411 I2C 400 kHz / 100 Hz: PASS (device checks).**
  - `steady`: **PASS** (`10,015` good, `0` lost, H723 `overruns=0/0`, loop
    `800/2322 µs`, `requests=resets=12,660` confirming SWRST at AF before Stop
    on silicon, all error counters `0`, `max_service_us=285 µs`, `link=4316 B`,
    `stats=3300 B`).
  - `i2c-abort`, `sda-held`, `sda-release`, `scl-held`: **PASS (device checks;
    `wave.json` pending without scope)**. D-19 20 ms release fired and
    recovered cleanly (`bus_release=373..878`, `partial=5` on `scl-held`).
- **9d-B3 F411 I2C 100 kHz / 50 Hz: PASS (device checks).** Flashed
  `i2c_100khz` (`b4b7ee89d6293f6e`): `steady` passed (`10,002` good, `0` lost,
  H723 `overruns=0/0`, loop `2982/8826 µs`, `requests=resets=11,330`, all error
  counters `0`, `max_service_us=218 µs`, `link=4316 B`, `stats=3336 B`); all four
  recovery cases passed device checks (`wave.json` pending without scope).
  Reflashed `i2c` (400 kHz, `ea151f6d6f067281`) afterward.
- **9d-B4 straps (`0x30`–`0x33`, `--skip-malformed`): PASS (4/4).** Zero
  healthy-node losses, zero clears/reopens, absent-address aborts `+272..+274`
  at each strap.
- **9d-B5 `pair` (F411 `0x30` + S3 `0x28`, 400 kHz / 100 Hz): PASS sub-checks
  1–5; manual SDA tap pending.**
  - 10k exchanges: F411 `+10,044` (`0` lost, `link=4316 B`, `stats=3300 B`),
    S3 `+10,041` (`0` lost, `link=3836 B`, `stats=1732 B`), H723 loop
    `1622/4640 µs` (`0` overruns), `reply_age_us = 0/0`, budget `3000 µs / 38 ms`.
  - Stuck bus with both: `sda-held` (`clears=176`, `reopened=2`, `6` records)
    and `scl-held` (`clears=+120`, `reopened=+1`, `4` records) recovered clean.
  - Resets & tail: F411 `NRST` hold → S3 `0` lost; S3 `EN` hold → F411 `0`
    lost; 500-exchange tail → `0` malformed on both. Manual SDA taps missed
    the ~1 ms F411 read phase across 3 rounds (`partial_grown=[0,0,0]`;
    `b2-scl-held` observed `partial=5`).
- **Bench fix:** `host/test/bench/console.py` (`dtr=False` option) and
  `host/test/aux_hil_bench.py` (`check_f411_boot()` passes `dtr=True` so the
  F411 resends its `aux boot` line on Windows USB CDC; regression assertion
  added in `host/test/test_aux_hil_bench.py`).
- **Deferred:** D-21 Phase 12 items (above), `wave.json` scope captures for
  B2/B3 recovery cases, and the captured mid-reply cut on the shared bus.
  Also noted: `bench/layout.py:recovery_instruction()` fails with `NoneType`
  if a `CdcDevice` has `endpoint=None` when a leftover recovery file exists.

## Aux controller 10a and 10b (F411 bootloader)

Part 2 of [Phase 10a](aux_controller/phase-10a.md) (PR #338) ran on 2026-12-22 on
`desk-1` with H723 (`COM10`, `03cf7841c728839b`), F411 (`COM13`, DFU `355A377A3534`),
and S3 aux (`COM5`, powered at `0x28`); evidence in
`C:\hil\state\aux-10a-bench-20261222\` ([hardware log](hardware-log.md)).

- **Open facts settled on STM32F411 silicon (B0/B1):**
  - **Reset flags (`RCC_CSR`):** power-up `0x0e000000` (`BORRSTF | PINRSTF | PORRSTF`,
    `window=0`), external NRST `0x04000000` (`PINRSTF` only, `window=1`), software
    reset `0x14000000` (`SFTRSTF | PINRSTF`, `window=0`), IWDG reset (`hang`)
    `0x24000000` (`IWDGRSTF | PINRSTF`, `window=0`). Internal resets do set `PINRSTF`
    too, confirming D-26's rule (`PINRSTF` with no other reset flag).
  - **SRAM retention:** confirmed across software (`Launch`), pin (`NRST`), and IWDG
    resets (handoff block and D-13 session ID preserved).
  - **Flashing:** confirmed `STM32_Programmer_CLI` erases only the sectors each `-w`
    touches (`[0 1]` bootloader, `[3 4]` app, `2` record), leaving other regions intact.
- **Bench fixes found and verified on hardware:**
  - `boot_spi`/`boot_i2c` `main()` stack frame (~17.4 KB) overflowed the 12 KB stack
    (`0x20003000`); raised `main_stack.boot_bytes` to `24576` in `memory_map.json`
    and added `-Wstack-usage=<boot_bytes - 4096>` in `CMakeLists.txt`.
  - `boot_startup.s` set `SCB->VTOR = g_pfnVectors` before `SystemInit()`, which
    unconditionally reset `VTOR` to `0x08000000` (faulting on the first link IRQ
    during the window); moved `SystemInit()` before the `VTOR` write.
  - F411 `console` task free stack dropped to `924 B` (< 1 KiB) with the boot handoff;
    raised `kConsoleStackBytes` to `4096` (`1,948 B` free on silicon).
  - `aux_hil_bench.py` `hold()` kept `event_stream` holding `COM10` open while polling
    `link()`/`arm` (`Access is denied` on Windows); closed `event_stream` after a 3 s
    capture before polling, with a regression test in `test_aux_hil_bench.py`.
- **10a B0–B5 verdicts:**
  - **B0:** PASS (`aux-f411` zero warnings on Windows, `version.py --check`, disjoint DFU sectors).
  - **B1/B2 (SPI):** PASS (`boot`: `0x0e000000`/`0x04000000`, `sha_us=143,905 µs`;
    `window`: `program=1` seen for `20` frames / `190.0 ms`, `AuxInBootloader` not raised,
    recovered `CYCLIC` in `550.0 ms`; `hang`: IWDG `0x24000000` `window=0`, NRST window
    opened before `hang`).
  - **B3 (SPI):** PASS (`--no-record`: `AuxInBootloader` + `BootloaderHold arg0=3`, ARM
    refused, cleared by full flash; `--app-only`: `BootloaderHold arg0=4` `BadImage`, ARM refused).
  - **B4 (SPI):** PASS for `steady` (`10,200` good, `0` lost, H723 max `84 µs`), `hello`
    (device checks complete, max `72 µs`, `wave.json` pending without scope), and `reset`
    (`max 67 µs`, `record_tick_us 29 µs`, `-43 µs` vs baseline). Disarmed `closed-loop`
    (4096 B) deferred (optional loopback not fitted).
  - **B5 (I2C):** PASS (`boot`, `window` `22` frames / `210.0 ms`, `hold` `arg0=3`,
    `BadImage` `arg0=4`, `steady` 400 kHz `10,030/0` `requests=resets=12,649`, `peer 0x30`
    `+271` absent aborts / `0` lost, `steady` 100 kHz `10,012/0` under the same `boot_i2c`;
    restored to `boot_i2c` + 400 kHz `i2c`).
- **Deferred from 10a (equipment-dependent follow-up / Phase 12):**
  - **B4 disarmed `closed-loop` (4096 B):** wire `PD0/PD1/PE7/PE8 ↔ PA6/PA5/PB6/PB7`
    with 10 kΩ pull-downs, declare `[boards.aux.motor_roles]`, and run
    `aux_hil_bench.py --main h723 --transport spi --case closed-loop --stack-bytes 4096`.
    Pass: gain ack, live `500 → 1000 Hz` / `telemetry 0 → 1` reconfigure, `0` missed
    control ticks / timer errors / driver errors, `0` H723 overruns, all tasks `> 1 KiB`
    free stack, layout restored disarmed, and meter confirms all four lines low.
  - **B4 `hello` `wave.json` scope capture:** capture SPI2 wire timing with an
    oscilloscope/logic analyzer and validate via `aux_hil_bench.py --review`. Pass:
    `cyclic_us < packed_us < 1000 µs`, `hello_us > 0`, and packed exchange fits within
    `effective_timeout_ms`.

Part 2 of [Phase 10b1](aux_controller/phase-10b1.md) (PR #353) ran on 2026-12-22 on
`desk-1` at `0a962a92` with H723 (`COM10`, `623ce819d21d19c8`, core v15), F411
(`COM13`, DFU `355A377A3534`), and S3 aux (`COM5`, `0a962a92` `i2c` v4 at
`0x28`); evidence in `C:\hil\state\aux-10b1-bench-20261222\`
([hardware log](hardware-log.md)). All steps B0–B5 **passed**:

- **B0 flash:** H723 (`COM10`, core v15 via DFU), F411 (`COM13`, `spi` then
  `i2c` 400 kHz via DFU), and S3 aux (`COM5`, updated from v3 to `0a962a92`
  `i2c` v4 at `0x28`).
- **B1/B3/B5 SPI (`10 MHz / 1 kHz`):** refused `i2c` image
  (`AuxUpdateImage=79`); full update `6,015 ms` (`12,849 B/s`, `erase 2/2`,
  `resets=2`); cut at `24,576` (`programmed=24,480`), ARM refused
  (`AuxUpdateActive=76`), resumed in `3,628 ms`; NRST mid-erase restarted and
  finished (`hold_reason=5`, `resets=7`, `state=done`); NRST mid-transfer
  (`programmed=14,280`, `error=link_lost`, `hold_reason=5`, `AuxInBootloader`,
  ARM refused `BlocksArm=39`) recovered in `5,830 ms` (`13,256 B/s`,
  `resets=1`). Loop `core_loop_0`: `0` overruns, max `71 µs`, lowest stack
  `main=1,872 B`.
- **B2/B3/B5 I2C (`400 kHz / 100 Hz`, S3 peer `0x28`):** refused `i2c_100khz`
  image (`AuxUpdateImage=79`); full update `40,242 ms` (`1,905 B/s`); cut at
  `24,576` (`programmed=23,460`), resumed in `26,814 ms`; NRST mid-erase
  finished (`hold_reason=5`, `resets=3`); NRST mid-transfer
  (`programmed=9,180`, `link_lost`, `hold_reason=5`) recovered in `40,060 ms`
  (`1,914 B/s`, `resets=1`). S3 peer stayed cyclic (`good_cycles=39,364`,
  `lost_cycles=1`, `0` lost during run, `reset_count=0`). Loop `core_loop_1`:
  `0` overruns, max `4,696 µs` (unchanged), lowest stack `main=1,872 B`, F411
  driver `requests=resets=1000`, `0` errors.
- **B4 hung app:** SPI (`6,963 ms`, `16.4 KB/s` xfer, `0` overruns, max
  `75 µs`) and I2C (`41,144 ms`, `1,863 B/s`, `resets=1`, peer `0` lost, `0`
  overruns, max `3,168 µs`) both recovered through the `PD10 → NRST` window.
- **Bench fix:** `host/test/aux_hil_bench.py` prompts for the `--hung` DFU flash
  before `saved_layout()` (so H723 aux buses stay idle during ROM DFU), skips
  `check_f411_boot()` and the initial `bench.cycle()` wait, and populates
  `report['aux']` from `aux_final` (with regression test in
  `host/test/test_aux_hil_bench.py`).
- **Final board state:** H723 (`COM10`) disarmed loops-only (`1000/100 Hz`) on
  `0a962a92` core v15 (`623ce819d21d19c8`); F411 (`COM13`) on `0a962a92`
  `boot_i2c` + `i2c` 400 kHz (`cbd288dc1598dace`, `0x30`, `bootloader=0.3.2`,
  `requested=1 installed=1`); S3 aux (`COM5`) on `0a962a92` `i2c` v4 (`0x28`);
  `C:\hil\bench.local.toml` restored.

## Aux controller 11 (ROM recovery of an aux)

Part 2 of [Phase 11](aux_controller/phase-11.md) (PR #355) ran on 2026-12-23 and
2026-12-24 on `desk-1` with the H723 (`COM10`), the F411 (`COM13`, DFU `355A377A3534`)
and the S3 aux (`COM5`, `0x28`); evidence in
`C:\hil\state\aux-11-bench-20261223\` ([hardware log](hardware-log.md)). All
steps B0-B4 **passed**:

- **B0:** PASS. `PD5` (the H723's `boot0`, unconnected) read low before a
  recovery, high while one was held and low after it was aborted.
- **B1 SPI** (`db667d4c`): PASS. `30,068 B` in `12,751 ms` (`2,358 B/s`), then
  an update of `77,284 B` in `5,979 ms`; the link cyclic again.
- **B2 I2C 400 kHz** (`1f028eda`): PASS. `30,308 B` in `27,078 ms`
  (`1,119 B/s`) with the S3 aux held in reset (`PE15` low) and cyclic again
  afterwards, then an update of `76,656 B`.
- **B3 failures** (both buses): PASS. BOOT0 not held ended in `rom` (detail 1);
  a recovery cut off after the erase held ARM and `boot0` until the abort, and
  a new one succeeded.
- **B4 timing:** PASS. No loop overrun (max run `97 µs` SPI, `6,253 µs` I2C),
  lowest free stack `1,872 B` (`main`).

Found on the bench and fixed:

- With a USB data cable, even to a charger, the F411's ROM often did not answer
  on SPI. Recovery needs a cable without data wires
  ([protocol](../docs/protocol/aux-update.md#recovery)).
- The I2C recovery overran the 100 Hz loop when the S3 aux left reset (4 of 50
  repeats): the H723's I2C unit was left BUSY and the next transfer timed out.
  The STM32 I2C master now resets the unit when BUSY is set before a START
  (80 repeats: 6 resets, no timeout or overrun).

Still deferred: recovery with a wired BOOT0 (see the
[Phase 12 fixture checks](#three-microcontroller-digital-fixture-phase-12)), and
the checks of the changed I2C master (`1f028eda`, every H723 I2C bus) that
Phase 11's wired harness ruled out or its cases didn't cover:

| Check | When | Pass evidence |
|---|---|---|
| H723 bare-board checks: `aux_hil_bench.py --main h723 --case bare`, which includes the missing `imu.i2c` | Aux Phase 12, before its wiring (`PB8`/`PB9` unconnected) | SPI and I2C bare layouts pass: overload raises and clears, `LinkDown` alone blocks ARM, the missing `imu.i2c` ends in `InitFailed` with ARM refused, and every task keeps over 1 KiB of free stack. The layout is restored, disarmed. |
| F411 I2C at 400 kHz: `sda-held`, `sda-release`, `scl-held`, `i2c-abort` | Aux Phase 12 | Each case passes as in [Phase 9d](#aux-controller-9d-f411-on-i2c-two-aux-on-one-bus): the held lines raise and clear `BusFault`, and cyclic traffic resumes. Record `UnitResets` and `Timeouts` before and after. |

## Static analysis (deferred to Q8)

| Phase | What changed | Pass criteria |
|---|---|---|
| Q1 (PR #473) | Lint fixes in hardware-only script paths not exercised by S3 `bare`: `firmware/test/uart_comm/pytest_uart_comm.py`, `host/test/hil/test_uart_comm.py`, `host/test/hil/test_fixture.py`, `host/test/hil/test_h723_fixture.py`, `host/test/hil/h723_conformance.py`, `host/test/bench/fixture.py`, `host/test/bench/h723_led.py`, `host/test/h723_uart_bench.py`, `host/test/aux_hil_bench.py`, `host/test/deploy_check.py`, and the powered/sensor `real` paths of `host/test/motor_smoke.py`, `servo_smoke.py`, `imu_smoke.py`, and `testgen_smoke.py` | Each script runs in its suite (S3 `hil-app`/fixture, H723 `bare`/fixture/UART, wired aux, powered motor/servo/IMU, and Pi deploy) without a Python error. |

## Pin drive P5 (bench)

[Phase P5](pin_drive/phase-p5.md) (PR #477) ran on 2026-12-25 and 2026-12-26 on
`desk-1` at `6223f87` across all four boards (S3 main, WeAct STM32H723, S3 aux
and WeAct STM32F411); evidence in `C:\hil\state\pin-drive-p5\` and the two HIL
run folders ([hardware log](hardware-log.md)). All steps B0–B5 **passed** with
no deferred checks:

- **B0 regressions:** H723 `hil.py run --board h723 --suite bare` (`7/7`,
  `20261225-165340-6223f87`) + `aux_bus_bench.py --main h723` PASS; S3
  `hil.py run --suite bare-bench` (`27/27`, 1 deferred `test_ota_bench`,
  `20261225-170915-6223f87`) PASS.
- **B1 S3 main (`COM3`, JTAG):** `actual_clock_hz = 10 MHz`; all 11 output/bus
  pins confirmed at `auto` (`2`), live override (`0`), and post-`SAVE`+reboot
  (`0`); `LockedWhileArmed` (`detail=8`).
- **B2 H723 main (`COM10`, ST-Link SWD) + GUI:** `actual_clock_hz = 10 MHz`
  (15 MHz requested); all 10 output/bus pins confirmed at `auto`, live override,
  and post-`SAVE`+reboot; **H723 compensation cell** `SYSCFG_CCCSR = 0x101`
  (`en=1, cs=0, ready=1, hslv=0`) and `RCC_CR = 0x0F03C1A5` (`csion=1,
  csirdy=1`) confirmed live and post-reboot with QSPI NOR `SAVE` unaffected;
  `LockedWhileArmed` (`detail=8`). `gui_drive_tests.exe benchDrive` passed at
  15→10 MHz and 20→20 MHz, and live `drivelink-gui.exe` visual check on
  H723 + F411 20 MHz SPI passed.
- **B3 H723 + S3 aux (`COM5`, JTAG):** SPI (`2 MHz`, `miso/servo/motor` `2→0`
  live, RTS restart `resets=1`, and post-`SAVE`+reboot) and I2C (`400 kHz`,
  `0x28`, `sda/scl/servo` `2→0` live and post-`SAVE`+reboot, plus pin_drive/D-22
  default-during-HELLO observed in GDB) all passed.
- **B4 H723 + F411 (ST-Link SWD):** I2C main-side (`PB9/PB8` `1→0` kept across
  SDA-held reopen `recoveries=87, recreated=1`) and aux-side (`PB3/PB10/PA8`
  `1/1/1→0/0/2`, `SYSCFG_CMPCR=0x101`); SPI aux-side (`PB14/PA8/PA6/PA5`
  `1/1/1/1→0/2/2/0`, `SYSCFG_CMPCR=0x101`), restart (`resets=1`), 10 MHz
  4-level sweep (`medium` 0 lost, `high` +258, `very_high` +735), and 20 MHz
  SPI `auto` step-up (`PB14=2`), `low` (`PB14=0`) `LinkDown` without fallback
  (`pin_drive/D-18`), and recovery to `auto`.
- **B5 F411 bootloader:** pre-PIN_DRIVE `boot_i2c` (`f96830e8`, `78,392 B` in
  `41.3 s`, `DriveNotApplied` raised against old bootloader and cleared on new
  app); current `boot_i2c` (`low`, mid-update SWD `PB3/PB10=0`, `41.2 s`,
  `DriveNotApplied=0`); current `boot_spi` (`low`, `79,024 B` in `6.1 s`,
  `DriveNotApplied=0`).
- **Bench fixes:** enabled `esp_driver_usb_serial_jtag` and
  `CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y` in `aux_controller/targets/esp32s3`
  (matching main S3 M5 `24f42cb4`) so normal S3 aux images keep USB-JTAG
  powered on boot; hardened `host/test/pin_drive_bench.py` (2-agreeing-reads
  SWD filter for ST-Link V2 clone `+4` word shifts, single-halt OpenOCD TCL
  reads via `jtag.py server` for live S3 aux links, per-loop `SET` batches).
- **Final board state:** H723 (`COM10`) on normal `stm32h723` (`6223f87`,
  `5b34efd6cd1dd5b9`), disarmed `1000/100 Hz` loops-only; S3 aux (`COM5`,
  `5B5E080134`) on `aux-i2c` (`400 kHz`, `0x28`, USJ enabled, cleanly reset
  after JTAG); F411 (`COM13`, unplugged) on current `boot_spi` + `spi`; S3 main
  (`COM3`, unplugged) restored disarmed loops-only (`0.3.2+gefc048d` after Q1
  B1). `C:\hil\bench.local.toml` untouched, no locks or recovery files pending.
