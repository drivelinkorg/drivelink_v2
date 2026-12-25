# IMU modules

`imu.i2c` (type `0x30`) is an I2C IMU whose `model` param selects the sensor
(see [Models](#models)). It runs in a non-real-time loop, normally the factory
sensor loop at 100 Hz. vdev runs the real type over simulated BNO055 and
MPU6050 sensors on every `bus.i2c` unit (see the
[virtual device](../../host/vdev/README.md#simulated-i2c-sensors)).
Discover items through the ordinary core describe family; the generated
[`imu.i2c`](types/imu.i2c.md) table holds their IDs. IMU diagnostic records use
the portable category and raw code from [diag v4](diag.md).

## Models

`model` (param `0x66`, an enum, `reboot_required`) selects the sensor driver
and which items apply: `bno055` (0, the default) or `mpu6050` (1).

- Every item exists for every model, and its description names the model it
  applies to.
- Params of the other model are stored and ignored; its actions are refused
  with `InvalidArgument/WrongModel` (detail 75) before any bus access.
- Param ids 1, 2, 4, 5 and 7 are retired and never reused.

[Model bno055](#model-bno055) and
[Calibration actions and persistence](#calibration-actions-and-persistence)
apply to model `bno055`, [Model mpu6050](#model-mpu6050) to the MPU6050, and
the other sections to both.

## Configuration and startup

The real type needs a [`bus.i2c`](types/bus.i2c.md) instance on its loop.

- Set the IMU's `bus` ref and its sensor address. Set SDA, SCL, the I2C unit,
  the clock and the transfer timeout on the bus.
- `address` takes 0x28–0x69, and `start()` accepts only the model's addresses,
  before any bus access: the BNO055 answers at `0x28` (default) or `0x29`, the
  MPU6050 at `0x68` (AD0 low) or `0x69` (AD0 high).
- Auxes and IMUs on one bus use distinct 7-bit addresses.
- Layout validation rejects references to another loop or a bus type other
  than `bus.i2c`.

An unset ref, a duplicate or wrong address or a missing sensor fails startup
with `imu_i2c.InitFailed` and prevents ARM. Its stage names the step:

| Stage | Failed step | arg1 |
|---|---|---|
| 2 | The bus reference, the address claim, or an address the model doesn't accept | The address |
| 3 | BNO055 identity and config | 0 |
| 4 | BNO055 calibration restore | 0 |
| 5 | MPU6050 identity | The WHO_AM_I value read, 0 on a bus error |
| 6 | MPU6050 config readback | 0 |
| 7 | MPU6050 sample rate above 1 kHz, before any bus access | The rate in Hz |

A saved layout whose IMU has no bus assigned: keep the IMU instance and add or
select a `bus.i2c` on its loop with the sensor's SDA/SCL pins, unit, clock and
timeout. Assign the bus in the IMU's Wiring settings, save and reboot. The
IMU's address, startup mode, calibration profile and measurement divisors stay
on the existing instance.

## Model bno055

### Modes

`startup_mode` persists and requires SAVE/reboot. Modes are 0 CONFIG, 1 ACCONLY,
2 MAGONLY, 3 GYROONLY, 4 ACCMAG, 5 ACCGYRO, 6 MAGGYRO, 7 AMG, 8 IMU, 9 COMPASS,
10 M4G, 11 NDOF_FMC_OFF and 12 NDOF (default). The paused `set_mode(mode u8)`
action changes the current mode; `actual_mode` reports it. This action leaves
`startup_mode` unchanged. Mode 255 means the driver cannot establish the mode.
While armed, the core refuses `set_mode` and the paused calibration actions
on a loop that hosts `link.aux`.

### Signals

Signals include Euler yaw/roll/pitch (rad), quaternion w/x/y/z, linear
acceleration, gravity and accelerometer vectors (m/s2), gyro (rad/s), magnetic
field (uT), temperature (integer degC) and calibration levels sys/gyro/accel/mag
(0–3). The sensor axes/signs are explicitly configured to native X/Y/Z
(`AXIS_MAP_CONFIG=0x24`, signs 0). Euler uses the BNO055 Windows convention:
heading/yaw increases clockwise, pitch is -pi to +pi, roll -pi/2 to +pi/2.
A ROS consumer must account for the sensor frame and convention.

`available` identifies signal families meaningful in the actual mode:

| Bit | Family |
|---|---|
| 0 | Euler |
| 1 | Quaternion |
| 2 | Linear acceleration |
| 3 | Gravity |
| 4 | Accelerometer |
| 5 | Gyroscope |
| 6 | Magnetometer |
| 7 | Temperature (accelerometer source, only with accelerometer enabled) |
| 8 | Calibration status |
| 9 | Yaw relative: measured from where the sensor started, and drifting. Set by the MPU6050 only: the BNO055 never reports it, although its yaw is relative too in the modes that fuse without the magnetometer (IMU) |

### Validity and age

- `valid` requires a complete successful burst, matching mode and units, and
  running SYS_STATUS (5 for fusion, 6 for raw modes). CONFIG publishes invalid
  data.
- SYS_ERR is read only through SYS_STATUS=1: some sensors keep a stale nonzero
  code while running. Only OPR_MODE bits 3..0 are the mode; the reserved upper
  bits are ignored.
- `sample_count` advances only on complete success, by one per tick that
  publishes, also when the MPU6050 read several samples. `sample_age_us` grows
  since the last successful sample was measured (for the BNO055, the midpoint of
  its read) and saturates at 0xFFFFFFFF (also its value before any sample).
- Failed reads retain numeric values, mark invalid and raise the non-disarming
  `ReadFailed` warning. A healthy sample clears it.
- Source-link age measures core publication age; consumers needing sensor
  freshness must also use sensor validity/sample age.
- Paused actions stop publication from the entire owning loop until they
  finish.

A sensor-only reset, changed units or internal error cannot publish a fresh
valid sample. Reboot the device to reinitialize a reset sensor and reapply saved
calibration. An explicit mode action can recover an uncertain mode write when
the rest of the sensor configuration is intact. Startup and mode actions wait
for initialization readiness with bounded polling; internal errors fail them.

### Timing

The sample uses one 54-byte burst (0x08–0x3D). At 100 kHz it needs about 5.1 ms
before stretching or scheduling; 400 kHz is the default. At FreeRTOS 100 Hz,
the requested timeout is rounded up with one extra tick: 20–30 ms per IDF
wait. FIFO progress/recovery can use several waits. Pathological bus delay,
multiple sensors in one loop, or an excessively fast loop can still trigger
the ordinary LoopStalled safety response.

Reference: [Bosch BNO055 datasheet revision 1.8](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bno055-ds000.pdf),
sections 3.3, 3.6–3.7, 3.11 and 4.3.

## Measurement scaling

Each `imu.i2c` instance has live, persistent `f32` divisors for its
published measurements, whatever its model. The board divides decoded values before publishing.
The BNO055's Euler angles and quaternion keep reporting its on-chip orientation.
The MPU6050's orientation is computed from the divided gyro and accel, so those
divisors change it too; the `linear_accel` and `gravity` divisors only scale
those signals.

| Parameters | Published measurements |
|---|---|
| `calibration.gyro_scale_x/y/z` | `gyro.x/y/z` |
| `calibration.accel_scale_x/y/z` | `accel.x/y/z` |
| `calibration.linear_accel_scale_x/y/z` | `linear_accel.x/y/z` |
| `calibration.gravity_scale_x/y/z` | `gravity.x/y/z` |
| `calibration.mag_scale_x/y/z` | `mag.x/y/z` |
| `calibration.temperature_scale` | `temperature`, rounded to the nearest whole °C, with ties away from zero |

The default divisor is `1.0`, including for a saved configuration that lacks
these parameters. Finite values are clamped to `0.1`–`10.0`. Use
Layout → Params in the GUI or discover the parameter IDs with CLI `items 48`.
For example, for instance 0 and a measured gyro Z rate 3.2% high, use
`drivelink-cli --endpoint serial://COM3 set 48:0:88=1.032`. The next successful
sample uses the new value. Use SAVE to keep it across reboot or REVERT to
restore the saved value. Downstream consumers receive the scaled signals.

The ordinary parameter transaction stores the divisors. The sensor calibration
actions and exported profile handle the BNO055's offsets, radii, and SIC matrix.

## Model mpu6050

The MPU6050 (InvenSense, now TDK; end of life) is a 6-axis accelerometer and
gyro. Set `model` to `mpu6050` and `address` to `0x68` or `0x69`, then SAVE and
reboot.

| Param | Values (default first) | Applies |
|---|---|---|
| `mpu6050.gyro_range` (103) | `dps_500`, `dps_250`, `dps_1000`, `dps_2000` | reboot |
| `mpu6050.accel_range` (104) | `g_4`, `g_2`, `g_8`, `g_16` | reboot |
| `mpu6050.dlpf` (105) | `hz_44`, `hz_260`, `hz_184`, `hz_94`, `hz_21`, `hz_10`, `hz_5` (accel bandwidth) | reboot |
| `mpu6050.sample_rate_div` (106) | 0–255, default 4 | reboot |
| `mpu6050.gyro_bias_x/y/z` (107–109) | rad/s, ±10, default 0 | next sample |
| `mpu6050.accel_offset_x/y/z` (110–112) | m/s², ±50, default 0 | next sample |
| `fusion.gain` (113) | 0–5, default 0.5 | next sample |
| `fusion.accel_rejection` (114) | degrees, 0–90, default 10, 0 = off | next sample |

The sensor samples at its gyro output rate divided by `1 + sample_rate_div`:
8 kHz with `hz_260`, 1 kHz otherwise. The defaults (`hz_44`, divider 4) give
200 Hz, more than twice the filter's bandwidth. A rate above 1 kHz fails the
start with stage 7, so `hz_260` needs a divider of 7 or more.

**Signals.** `accel.x/y/z` (m/s², raw / LSB per g × 9.80665), `gyro.x/y/z`
(rad/s), `temperature` (raw / 340 + 36.53 °C, then rounded as above), the
[orientation](#mpu6050-orientation) signals,
`valid`, `sample_age_us`, `sample_count` and `available`, which is exactly
bits 0–5, 7 and 9 (`0x2BF`). The model publishes no magnetometer or
calibration levels; those signals keep their defaults and `available` leaves
their bits clear.
The values are in the sensor's native frame, the axes of the datasheet's
orientation figure (PS-MPU-6000A §7.1): X and Y in the package plane, Z out of
the top, positive rotation by the right-hand rule. Face up and at rest,
`accel.z` reads about +9.81 m/s². Mounting belongs to the host (TF).

**Offsets, then divisors.** Each published sample subtracts
`mpu6050.gyro_bias_*` and `mpu6050.accel_offset_*`, then divides by the
`calibration.*_scale_*` divisors in [Measurement scaling](#measurement-scaling).
Bias and offset are live params: the next sample uses them, and SAVE keeps
them.

**Saturation.** A raw axis at +32767 or −32768 counts `Saturated` (code 5)
once per tick, whichever of its samples clipped. The sample stays valid; choose
a wider range if it counts.

**Sampling.** The sensor's 1024-byte FIFO keeps every sample (accel,
temperature and gyro, 14 bytes) between ticks. Each tick reads its byte count
and then all the whole samples, at most 7 per transfer. The orientation uses
every one of them; the published values are the newest one's, and
`sample_age_us` is that sample's own age, estimated from the sample rate and
the times of the FIFO reads. A tick that finds no sample publishes nothing new:
the previous sample and its `sample_count` stay.

**Bus time.** The bus reserves the reads of one loop period, and
`BusOverloaded` blocks ARM when they and the bus's other users need more than
half of it. The defaults fit at 400 kHz, with about 1.7 ms of a 100 Hz loop's
5 ms. **At `clock_hz` 100000 they don't** (5.6 ms): use a divider of 9 or more,
or a 50 Hz loop. 1 kHz sampling on a 100 Hz loop needs 400 kHz (4.4 ms), with
almost no room for an aux on the same bus.

**Overflow.** A FIFO without room for another sample counts `FifoOverflow`
(code 7) and restarts empty, because the oldest bytes are gone. Samples are
invalid until the next one arrives, normally two ticks later. The FIFO holds 72
samples, so a loop slower than 72 sample periods (2.8 Hz at 200 Hz, 14 Hz at
1 kHz) overflows every time and never publishes: raise the divider or the
loop's rate.

**Readback.** About once a second a tick also reads part of the configuration
back, alternating the config registers (0x19–0x1C) and USER_CTRL with
PWR_MGMT_1. A value that differs from the configuration starts a reinit.

**Recovery.** Four things start a reinit: a stall, a readback mismatch, three
ticks with a failed transfer and no sample between them, or three ticks in a row
whose FIFO doesn't hold whole samples. After a failed FIFO read the FIFO
restarts. The stall time is

T_stall = max(50 ms, 3 · max(T_sample, T_tick) + 2 · T_tick),

judged only on a tick that found no sample in the FIFO, so a late tick never
raises a false stall. A stall raises `Stalled` (code 6, latched until
the next published sample). The reinit runs one step per tick with no sleep:
reset, a 100 ms wait, wake with the gyro X PLL clock, the 4-byte config
write, the choice of what enters the FIFO, a config readback, then a 50 ms settle.
Samples are invalid until the settle has passed. A failed step ends the
attempt, and the next attempt starts after 1 s. `Reinit` (code 4) counts every
attempt. Failed transfers raise `ReadFailed`, which a published sample
clears. None of these gates ARM.

**Action `calibrate_gyro_bias`** (774) measures `mpu6050.gyro_bias_x/y/z` on a
sensor at rest. It runs paused, for about 1 s: it averages 0.8 s of samples
at 200 Hz with the configured range and filter, then restores the configured
rate.

- **Success** replaces the three params, whatever they were, and marks the
  configuration for SAVE. The orientation keeps its heading and takes the tilt
  from the accel again.
- **A moving sensor** answers `Busy/SensorMoving` (detail 82) and leaves
  the params as they were: a gyro axis that varies by more than 0.5 °/s or an accel axis by more
  than 0.2 m/s² (one standard deviation), or a gyro axis that averages more than
  30 °/s.
- **A slow, steady turn passes as bias**, because a gyro at rest can read up to
  ±20 °/s. Make sure that the robot stands still.
- **Either way** samples are invalid until the next one arrives, the tilt is
  taken from the accel again, and a turn during the action is missing from the
  yaw.
- **In the GUI** the instance's Calibration tab runs it, after asking whether the
  robot stands still, and shows the bias before and after
  ([panel README](../../host/gui/modules/imu.i2c/README.md#the-mpu6050-panel)).
- **During a reinit** it answers `Busy/WrongState`. A failed transfer, or a
  sensor that stops sampling, answers `Fault/BadValue`, reports `ActionFailed`
  and starts a reinit.

The BNO055 refuses this action, and the MPU6050 the BNO055's four, with
`WrongModel`.

**ROS.** The `drivelink_hardware` plugin exports orientation only when a
sensor says it has it. Its sensor param `orientation` is `required` (the
default: activation, and `read()` on a valid sample, fail when `available`
lacks bit 1) or `unknown` (the identity quaternion, with no orientation
interfaces read from the device). Bringup's `imu_orientation:=false` sets
`unknown` and marks the broadcaster's orientation covariance unknown
(`static_covariance_orientation[0] = -1`). Use it for BNO055 modes without
fusion. The MPU6050 passes `required`; give bringup `imu_yaw_relative:=true`
for it, which sets a very large yaw variance.

### MPU6050 orientation

The main controller fuses every sample from the FIFO, each with its own time step,
with x-io Fusion ([imu_fusion](../../firmware/components/imu_fusion/README.md)).
The input is the gyro and accel after the offsets and divisors.

| Signal | Meaning |
|---|---|
| `quaternion.w/x/y/z` | Turns sensor axes into Earth axes: Z up, X where the sensor's X pointed at the start |
| `yaw`, `pitch`, `roll` | The quaternion's right-handed Z-Y-X angles in rad: yaw counter-clockwise in ±π, pitch ±π/2, roll ±π. The BNO055's differ in sign and range ([Signals](#signals)) |
| `gravity.x/y/z` | m/s² in the sensor frame; +9.81 on Z when level, as `accel` reads at rest |
| `linear_accel.x/y/z` | `accel` − `gravity` |

- **Yaw is relative** (`available` bit 9). There is no magnetometer, so yaw is
  the integrated gyro: 0 at the first sample, and drifting by the gyro's Z bias.
- **Set the gyro bias first.** The MPU6050's zero-rate output can be off by up
  to ±20 °/s. At the default gain each °/s left on X or Y tilts the result by
  about 2°, and on Z turns the yaw by 1° each second. Hold the sensor still, run
  `calibrate_gyro_bias` and SAVE. The bias moves with temperature, so repeat it
  once the board is warm.
- **Start.** The first sample already has a tilt, taken from its accel. For the
  next 3 s the accel corrects the tilt faster than later on, so a start in
  motion settles.
- **`fusion.gain`** is how fast the accel corrects the tilt. A higher gain
  shrinks the bias tilt in proportion and lets more of the accelerations of
  motion through; 0 leaves the tilt to the gyro after the start.
- **`fusion.accel_rejection`** ignores the accel while it points more than this
  angle away from the estimated gravity, as in a push or a turn. After 5 s of
  that the accel is trusted again.
- **Gaps.** After a reinit, the bias action or a gap longer than the stall time,
  the tilt is taken from the accel again, with the heading that turns the sensor least from
  its last orientation. So a sensor that didn't move keeps its orientation, and
  a turn about the vertical during the gap is missing. If roll and pitch both
  changed, the `yaw` angle shifts too: by 1° for 10° each, by 9° for 20° and 50°.
- **A clipped gyro** (`Saturated`) restarts the fast 3 s tilt correction and
  keeps the yaw; the part of the turn above the range is lost.

References: MPU-6000/MPU-6050 Product Specification PS-MPU-6000A-00 rev 3.4
and Register Map RM-MPU-6000A-00 rev 4.0 (TDK InvenSense).

## Calibration actions and persistence

The three calibration actions run paused:

- `calibration_read`: enter CONFIG, read offsets/radii/SIC, restore mode,
  return the blob and stage it in persistent parameters. Marks NVS dirty.
- `calibration_write`: validate and atomically stage a supplied blob in RAM.
  Marks NVS dirty. It performs no bus write.
- `calibration_apply`: write staged calibration in CONFIG and restore mode.
  Missing staged calibration fails with InvalidArgument/BadValue.

Bus/action failures return Fault/BadValue and report `ActionFailed` (arg0 action
id, arg1 actual mode, esp_err the bus/driver error). A failed read or malformed
write leaves staged calibration unchanged. Mode restoration is attempted after
calibration transfer errors; an uncertain mode is exposed as 255.

The action blob is exactly 42 bytes, little-endian:

`version u8=1 | has_sic u8 (0/1) | 20 * i16`

The twenty values are accel X/Y/Z/radius, gyro X/Y/Z, mag X/Y/Z/radius, then
the nine SIC matrix coefficients in row-major order. Offsets and SIC use signed
16-bit sensor values; radii accept 0–32767. SIC coefficients use the sensor's
Q14 representation. `has_sic=false` leaves the hardware SIC matrix unchanged;
all nine values remain present in the blob. Hardware reads include SIC.
Wrong versions, lengths, flags or negative radii are rejected before mutation.

The GUI's calibration panel keeps profiles on the PC in a versioned JSON file
of the decoded fields with provenance (device, instance, levels at read
time); the format is in
[host/gui/modules/imu.i2c/README.md](../../host/gui/modules/imu.i2c/README.md).
The file names the type and model `bno055`; a file with the type's older name
(`"type": "imu.bno055"`) still imports into an `imu.i2c` instance.

`calibration.valid` records blob presence. Physical calibration quality is
reported by the four calibration-status levels. The BNO055 profile should be
captured after full calibration. Fusion automatically updates offsets/radii,
so exact hardware comparisons belong in CONFIG with fusion stopped.

The staged fields are ordinary typed persistent parameters (`calibration.*`):

- Explicit SAVE commits them with the layout through the existing complete-
  generation A/B transaction. Calibration actions never write flash.
- Boot applies a saved valid calibration before selecting `startup_mode`;
  restore failure fails the instance and prevents ARM.
- REVERT restores staged values; applying them to the current sensor requires
  `calibration_apply` or reboot.
- Removal and factory reset use the normal instance-namespace lifecycle.

## Reserved diagnostic ids

Diagnostic source `0x12` (`imu`) and its codes, manager id 3 and started bit
`0x04` belonged to a removed IMU manager. They stay reserved and are not
reused.
