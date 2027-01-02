# DriveLink host tools

| Component | Responsibility |
|---|---|
| [libdrivelink](libdrivelink/README.md) | Typed C++ client sessions, service calls and discovered device state. |
| [CLI](cli/README.md) | Command-line access to a device over serial, TCP or an agent connection. |
| [Configuration file library](config_yaml/README.md) | YAML and JSON configuration files and descriptor-driven editor schemas. |
| [Update library](update/README.md) | Finds, downloads and checks versions of DriveLink, says whether they fit a device, and installs them. |
| [Virtual device](vdev/README.md) | Runs the firmware core and simulated modules for host integration tests. |
| [Desktop GUI](gui/README.md) | Operator interface with direct serial/TCP and remote agent connections. |
| [Linux agent](agent/README.md) | Owns device links and arbitrates command leases across clients. |
| [ROS hardware plugin](ros/drivelink_hardware/README.md) | Maps ros2_control state and commands through the agent. |
| [ROS bringup](ros/drivelink_bringup/README.md) | Launch files, controller configuration, diagnostics and recovery for the example robot. |
| [Host tests](test/README.md) | Unit, integration, smoke and bench programs, the bench library and the HIL suite. |

## Build

The [superbuild presets](superbuild/CMakePresets.json) include `linux` and
`windows-mingw` for GUI builds.

- **Windows**, from the repo root, to configure:
  `python tools/devenv.py host -- cmake -S host/superbuild --preset windows-mingw`.
  It links with [MSYS2's lld](../docs/development.md#toolchain-locations) when the
  launcher finds it, else with GNU ld, which takes minutes for the GUI programs.
- **Linux**, to build and test from the repo root:

  ```sh
  cd host/superbuild
  cmake --preset linux
  cmake --build --preset linux --parallel
  ctest --preset linux
  ```

- **Headless Linux:** configure with `cmake --preset linux-no-gui` in the
  superbuild and build with `cmake --build build/linux-no-gui --parallel`.
- **Output:** preset binaries are under `host/superbuild/build/<preset>/` in
  component directories such as `cli/`, `vdev/` and `gui/`.
- **WSL by hand:** choose a persistent build directory on the Linux filesystem
  to avoid dependency extraction locks on mounted Windows volumes.

See the [development guide](../docs/development.md#commands) for toolchain
setup, the [validation matrix](../docs/development.md#validation-toolsvalidatepy)
for host and installation checks, and the
[released package guide](https://drivelinkorg.github.io/drivelink_v2/reference/packages/)
for installation.

## Verification

- The automated host checks exercise discovery, identity, concurrency and
  transport through vdev. [host/test/README.md](test/README.md) maps every
  test program and says how each group runs; the
  [library checks](../docs/development.md#library-checks) have the probe
  commands and serial prerequisites.
- For an integration failure, run
  `ctest --preset linux -V -R '^host-integration$' --no-tests=error` from the
  superbuild, substituting the Windows preset as needed.
- To try the WeAct identity, single-core layout validation and USB link policy,
  use `drivelink-vdev --board weact_mini_stm32h723`. The default is
  `esp32s3_devkit`. Vdev advertises the module backends it can simulate.

## Smoke scripts

They are in `host/test/`, run from the repository root and drive a device
through the CLI. Port examples refer to the
[bench configuration](../docs/bench.md); `<cli>` is `drivelink-cli`, on
Windows `host/superbuild/build/windows-mingw/cli/drivelink-cli.exe`.

Unless its section says otherwise, a smoke script requires a disarmed device
with a clean loops-only layout and idle groups, refuses before any change
otherwise, and restores the layout and settings it found.

### Identity check

```sh
python host/test/identity_smoke.py --cli <cli> --endpoint serial://COM3 --probe <async_probe>
```

Use a disarmed device on normal firmware with saved settings and idle groups.
The script creates a temporary mock actuator and restores name, layout and
settings.

### Bare-board CLI check

Flash normal main firmware, then run:

```powershell
python host/test/hardware_smoke.py --cli <cli> --port COM3
```

- It requires a bare ESP32-S3 (UART0, here on COM3) or H723 (its USB port). Do not use
  this smoke script with motors or sensors attached.
- It refuses pending edits, dirty configuration, invalid layout or safe mode.
- It creates temporary mock instances, checks persistence, actions, status and
  diag, and restores the original layout, loop rates and system status rate.
  It creates no real motor or IMU instance.

### Motor controller smoke

For a clean loops-only device with idle groups:

```powershell
python host/test/motor_smoke.py --cli <cli> --endpoint serial://COM3 --loop-rate 1000
python host/test/motor_smoke.py --cli <cli> --endpoint serial://COM3 --boots 65   # only the start and velocity check, on each boot
```

Replace the endpoint with the vdev TCP URL to exercise the identical
controller. The script checks SAVE/reload, velocity and position tracking, mode
freshness, watchdog stop and re-arm, then restores layout and settings.

- **Tolerance.** Both mock and real motor paths check the settled average
  velocity from the position change over at least one second of host-measured
  time, and require velocity and position to stay within tolerance for a
  second.
- `--report` writes sample traces. `--stack-wait 35` pauses before teardown
  while holding the mock layout (`GetTaskStats` / external inspection).

#### Real modules

`--modules real` uses `actuator.pwm_dir` and `feedback.quadrature`, on a board or on
vdev, whose [plant](vdev/README.md#plant) is the motor. There the pins, units and limits
are those of vdev's board, and the loops run at 10 Hz. `test_motor.py` of the HIL suite runs it
on vdev with the simulated motor and without.

| Options | Set |
|---|---|
| `--pwm-pin`, `--dir-pin`, `--enc-a`, `--enc-b` | Pins |
| `--cpr`, `--gear` | Scaling |
| `--invert-motor`, `--invert-encoder`, `--no-pullup` | Polarity and pull-ups |
| `--pwm-unit`, `--quad-unit` | MCPWM and PCNT unit, or on an H723 the timers of the pins |
| `--duty-cap` (default 0.2), `--pwm-freq`, `--glitch-ns` | Duty cap, PWM frequency, encoder filter |
| `--probe-duty`, `--velocity-*`, `--position-*`, `--vel-k*`, `--pos-k*` | Tuning, targets and tolerances |

**On the bare bench board** (`--no-motor`):

```powershell
python host/test/motor_smoke.py --cli <cli> --modules real --no-motor --pool-check --freq-check --pwm-pin 4 --dir-pin 5 --enc-a 6 --enc-b 7
```

1. The modules start on real pins; the hardware force holds through arm, disarm
   and the watchdog; the duty cap holds and the count stays still.
2. `--pool-check`: four encoders on units 0 to 3 and six actuators on units 0
   to 5 (each at its own PWM frequency) start. A 5th encoder and a 7th actuator
   are refused at SET, for a unit past those and for a taken unit.
3. `--freq-check`: six actuators at six PWM frequencies run, reverse and stop.

**With a motor** (without `--no-motor`) it needs `--confirm-first-run`: wheels
off the ground, a current-limited supply, a low duty cap, a hand on the power
switch. It checks the encoder polarity in open loop before any closed loop.

#### Loop stall

`--stall` (with any form; `--stall-ms` 500-4000, default 2000) stalls the
control loop while it drives.

- It requires Fault/LoopStalled before the stall can have ended (judged from
  device data: the loop has not yet counted the stall's overruns), zero duty
  (and `forced` with real modules) after it, and ACK_FAULT and re-arm.
- Those signals come from the loop, so only a motor's encoder shows the
  monitor's force during the stall; the native tests prove the force without a
  tick.
- It needs a `CONFIG_CORE_BENCH_CRASH=y` firmware (flash the normal one
  afterwards) or a vdev started with `--allow-crash`, and refuses before any
  change otherwise.

#### In host integration

- Integration runs the mock form, with the stall, on a vdev with
  `--allow-crash`; on Linux it restarts that vdev on a serial PTY.
- Buffered status frames can survive between CLI sessions, so the smoke polls
  for Disarmed plus the Watchdog reason rather than treating its first queued
  status as current. Native tests verify the exact watchdog deadline.
- On the CH343 a CLI command or stream operation takes hundreds of
  milliseconds. The smoke feeds before mode writes and reuses its held-position
  sample to avoid an unintended watchdog gap. It never raises the firmware
  watchdog beyond its existing range.

### IMU smoke

```sh
python host/test/imu_smoke.py --cli <cli> --endpoint <endpoint> --modules sim --scenario-file <path>
```

It requires and restores a clean loops-only layout with idle groups. See the
[IMU contract](../docs/protocol/imu.md) for profile encoding and timing.

| `--modules` | Runs |
|---|---|
| `sim` | The real `bus.i2c` and `imu.i2c` on vdev's [simulated sensors](vdev/README.md#simulated-i2c-sensors), with the vdev started with the same `--scenario-file <path>` |
| `real` | A temporary same-loop `bus.i2c` and `imu.i2c` on a sensor; `--sda`, `--scl` and `--unit` (default 0) give the physical wiring, and both instances are restored with the rest of the original layout |

`--model` is `bno055` (the default) or `mpu6050` (address 0x68 by default).

**Simulated sensors.**

- The motion: gyro.z at 0.1 rad/s and the yaw turning at it, 0 after
  `imu-motion 0`; and `calibration.accel_scale_z`.
- For `bno055`, the calibration round trip with levels 0 before and 3 after.
- For `mpu6050`, `calibrate_gyro_bias` refused with `SensorMoving` at 1 rad/s
  and measuring 0.1 rad/s; the MPU6050 checks below; and `--recovery` by `i2c-unplug` and
  `i2c-replug`, then a sensor reset, NACKed and timed-out transfers and a held
  bus, each reported and cleared. The reset repeats (up to 10 times) until one
  shows as `Stalled`: a config readback can notice it first, and then only
  `Reinit` counts.
- `--missing-sensor` by an unplug before REBOOT.
- The HIL suite (`test_imu.py`) runs all of these on vdev, for both models and as both mains. With the sensors' noise
  on, it also checks the mean rate after `calibrate_gyro_bias`, the tilt, and the refusal at 1 rad/s.

**Real BNO055.**

- `--modules real --sda 41 --scl 42 --calibration-wait 300`: move the sensor as
  prompted until all four levels reach 3 (the script prints them every 5 s).
- `--skip-calibration` skips that wait and runs the profile, reboot and mode
  checks on the uncalibrated offsets.
- Exact profile comparisons run in CONFIG to avoid automatic recalibration.

**Real MPU6050** (`--model mpu6050`).

- Valid fresh samples at rest (|accel| near 9.81 m/s²) and `available` `0x2BF`.
- The orientation: it runs `calibrate_gyro_bias` at rest, then expects
  |gyro| under 0.1 rad/s, a unit quaternion, the fused tilt within
  2° of the accel's and |linear_accel| under 1 m/s². Keep the breakout still.
- A BNO055 action refused with `WrongModel`, `calibration.accel_scale_z`
  halving `accel.z`, and SAVE/reboot readback of its params.
- `--recovery` asks you to unplug and replug the breakout, then expects
  `ReadFailed` or `Stalled`, a counted `Reinit`, and valid samples again with
  the fault cleared.

**Missing sensor.** `--modules real --missing-sensor --sda 8 --scl 9` checks the
bare board's failed start (InitFailed stage 5 for `mpu6050`). It reports the
InitFailed stage when the boot record reaches the tool after REBOOT, and says so
when it doesn't.

### Servo smoke

```sh
python host/test/servo_smoke.py --cli <cli> --vdev <vdev> --pool-check
```

It exercises `actuator.servo_pwm` end to end on vdev (`test_servo.py` in the
CTest `host-hil-vdev-signals`):

- discovery and the unset-pin `InitFailed`;
- `stop_pwm`, `waiting_for_command` and the `testgen` step handoff;
- calibration, soft limits, live `trim` clamping and `max_speed` slew-rate
  limiting;
- the `release` and `park` actions, armed and disarmed (`NotArmed`);
- watchdog expiry in both `stop_pwm` and `hold_park`, and the `ConfigInvalid`
  interlock;
- `--pool-check`: the LEDC limits of 8 channels and 4 timers, refused at SET.

It requires and restores a clean loops-only layout with idle groups.

On a physical board over serial, pass
`--modules real --endpoint serial://COM3 --pwm-pin P` (on an H723 also `--unit` with the timer
of the pin and `--ledc-timer 255`) with either:

- `--no-servo` (and optional `--pool-check`) on a bare bench board, or
- `--confirm-first-run` (with `--min-us`/`--max-us` and `--pwm-freq`) when a
  servo is attached.

### Aux update smoke

```sh
python host/test/aux_update_smoke.py --cli <cli> --vdev <vdev>
```

It updates `bus.sim`'s aux through `link.aux`
([aux updates](../docs/protocol/aux-update.md)): the refusals, a full update, an
image of another version, and the CLI killed mid-update. It also checks that
aborting a partial bootloader recovery releases the second aux and that a full
recovery restores the target. `test_aux.py` runs it in the CTest `host-hil-vdev-aux`.

### Aux smoke

```sh
python host/test/aux_smoke.py --cli <cli> --vdev <vdev>
```

It exercises the aux types end to end on vdev's `bus.sim` and plant
([vdev README](vdev/README.md#aux-controllers)); `test_aux.py` runs it in the
CTest `host-hil-vdev-aux`.

- **Discovery:** the aux types, their `node` ref and plain aux pins, and
  `ConfigRejected`.
- **Raw I/O:** a `link.aux` node reaches cyclic after save and reboot; open loop
  and a `controller.cascade_pid` velocity loop through `actuator.aux_pwm_dir`
  and `feedback.aux_quadrature`; the `actuator.aux_servo_pwm` pulse.
- **Link loss:** the aux vanishing while armed (`present_mask` 0: `LinkLost`
  disarms, `LinkDown` blocks ARM) and coming back.
- **Closed loop:** an I2C-paced `controller.aux_cascade_pid` driving the vdev
  plant.
- **Over `bus.spi`:** `test_aux.py` also runs the raw I/O and the link loss (`spi-unplug`, `spi-replug`) on the real SPI bus
  module with the [simulated SPI aux](vdev/README.md#simulated-spi-auxes) of the board.

It requires and restores a clean loops-only layout with idle groups.

`testgen-start` and `testgen-run` use the target's descriptor to find its
`params_ready` action and wait up to five seconds for the aux to acknowledge
its latest gains before starting a test signal. `testgen-run` first waits while
disarmed and continues to feed the watchdog if it has to wait again after ARM.

### Aux bus bench

```sh
python host/test/aux_bus_bench.py --cli <cli> --endpoint serial://COM3 --confirm-bare-board [--report result.json]
```

It checks the device's SPI and I2C masters without a connected aux.

- **Pins (ESP32-S3):** SPI GPIO10–13, I2C GPIO4–5 and BOOT0 GPIO14–15. Run it
  only after the bench operator confirms those pins are disconnected.
- **H723 main:** `--main h723` takes the endpoint and the `aux_*` roles of the bare
  board from the bench inventory (`--inventory`, `--board`).
- **Checks:** instance startup, save/reboot, overload detection and clearing,
  and `LinkDown` as the sole ARM blocker.
- **Requires** a clean loops-only layout with idle groups, a real-time loop and
  a non-real-time loop. It runs one transport at a time and restores the
  original layout and rates after each.
- **Recovery:** if cleanup cannot finish, it prints a recovery command with the
  retained record. Use `--restore <record>` after regaining protocol access,
  including when the board is in safe mode.

See the [open check](../plans/hardware-checks/s3-main-aux-pair.md) of the wired pair.

### Capture smoke

```sh
python host/test/capture_smoke.py --cli <cli> --endpoint <endpoint> [--loop-rate 1000] [--expect-psram]
```

It adds three `actuator.mock` instances to the control loop and checks:

- a step response captured around a threshold trigger on the commanded duty;
- a manual capture forced with `capture-trigger` at a divider (with the
  CaptureDone event);
- ABORT and the WrongState refusals;
- the longest control tick with a 1-ref and a 16-ref capture.

Sample spacing is proven from the captured loop tick counter. Integration runs
it on vdev at 200 Hz; on the bare board use
`--endpoint serial://COM3`, with `--expect-psram` on an ESP32-S3. It requires and restores a clean
loops-only layout with idle groups.

### Test generator smoke

```sh
python host/test/testgen_smoke.py --cli <cli> --endpoint <endpoint> --loop-rate 1000 [--flash-write] [--report result.json]
```

It captures a generated step and linear chirp through the cascade controller and
mock motor, checks STOP/hold/fresh-command handoff and watchdog cancellation,
and restores the original loops-only layout and settings.

- Device loop counters prove timing. Windows/Linux vdev integration uses 50 Hz
  for desktop scheduling. Native tests cover exact waveform, arming and
  concurrency boundaries.
- A local frame proxy drops successful ARM replies and requires cleanup DISARM
  from both CLI run workflows.
- `--flash-write` measures disarmed SAVE during capture for XiP comparison;
  `--stack-wait` supports longer log-chirp/stack observation.

With a motor and encoder attached, use
`--modules real --confirm-first-run --pwm-pin P --dir-pin D --enc-a A --enc-b B --cpr C [--gear G] [--duty-cap 0.2 --probe-duty 0.1 --min-response R]`.
First-run procedure: wheels raised, a current-limited supply, a low duty cap and
a hand on the power switch. A positive step response is required before the
chirp.

See the [open hardware checks](../plans/hardware-checks/README.md) for outstanding
checks and the
[XiP measurements](https://github.com/drivelinkorg/drivelink_v2/blob/5027f7ab079f423ec29ab62528ca7dd3919473c8/plans/archive/f7b-implementation.md)
for the bench campaign.

### Time and loop placement

- `time_smoke.py --cli <cli> --endpoint <endpoint> [--duration 180] [--traffic]`
  checks the clock model; see the [CLI](cli/README.md#time).
- `loop_affinity_smoke.py --cli <cli> --endpoint <endpoint> [--stacks] [--bench]`
  checks loop placement; see the
  [loop-affinity checks](../docs/development.md#loop-affinity-checks).

## OTA

The device must be disarmed and already use the dual-slot partition table. A
board with an older table needs one migration over UART through
`python tools/bench_fw.py normal`, retaining NVS.

Build a distinct normal-config candidate without flashing it:

```sh
python tools/bench_fw.py ota-image
drivelink-cli --endpoint serial://COM3 ota-upload firmware/targets/esp32s3/build_ota_r8-xip/drivelink_v2.bin
drivelink-cli --endpoint serial://COM3 ota-status
```

- **Image.** The default is the r8-xip image. `--image generic` builds in
  `build_ota/`, and the baseline is then `build/drivelink_v2.bin`.
- **Descriptor.** The candidate must carry a DriveLink app descriptor for the
  connected MCU and board. The host uses the device's advertised slot capacity
  and verifies the candidate's ELF and hardware capability hashes after reboot
  before confirming.
- **Before confirming**, verify the running image identity after the upload and
  reboot.
- **To cancel** a prepared image (`--upload-only`) before boot selection, use
  `ota-abort`.
- **To roll back** with `--no-confirm`, reset the unconfirmed candidate.
- **If reboot acceptance is uncertain**, read STATUS and reconcile the running
  image and slot before acting. Never automatically repeat REBOOT.

See the [OTA recovery contract](../docs/protocol/ota.md) and the
[CLI commands](cli/README.md#ota).

### Bare-board regression

On normal firmware, with no motors or IMU:

```sh
python host/test/ota_smoke.py --cli <cli> --endpoint serial://COM3 --baseline firmware/targets/esp32s3/build_r8-xip/drivelink_v2.bin --candidate firmware/targets/esp32s3/build_ota_r8-xip/drivelink_v2.bin --stack-wait 45
```

- It checks retried, conflicting and gapped chunks, incomplete and hash-invalid
  FINISH, partial reset, prepared cancellation, confirmed boot, unconfirmed
  rollback, NVS settings and baseline restoration.
- After a failure it brings the board back to the confirmed baseline in its
  slot. `tools/hil.py` runs the same campaign as a case on both mains and builds the
  candidate itself.
- `--stack-wait` pauses before reset while the candidate layout is active.
- Host integration runs the same campaign on vdev with non-executable fixtures;
  those fixtures are never for hardware.
- TCP proxies cover lost replies, identity mismatch, an accepted but uncommitted
  reboot, and pipelined commands crossing the commit fence.
