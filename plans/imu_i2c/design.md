# IMU I2C (MPU6050) — Design

[Roadmap](roadmap.md) · [Status](status.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

DriveLink gains MPU6050 support by turning the BNO055 IMU type into one I2C
IMU type with a `model` setting (D-3). The MPU6050 driver is our own (D-1).
Orientation for the MPU6050 comes from a shared software fusion component
built on x-io Fusion (D-10, D-11). The work also replaces the IMU mock with
register-level simulated sensors on vdev (D-5, D-23).

Out of scope: the DMP (D-2), the auxiliary I2C master and an external
magnetometer, data-ready and motion interrupts, low-power modes, other
InvenSense dies (later `model` values, D-12), an MPU6050 on the aux
controller (it has no I2C master), and a fixture emulator (D-21).

---

## 1. Where we start (main at 264d07d)

- **The BNO055 module** (`firmware/components/mod_imu_bno055/`, 580 lines):
  - `driver.cpp` is a pure register driver over the blocking `Bus`
    interface (`include/mod_imu_bno055/bus.hpp`);
  - `module.cpp` adapts it to `mod_bus::I2cRegisters`. Its `start()`
    resolves the `bus` ref, claims the address, initializes, retries once
    after `recoverStartupFault()`, and rolls back on failure. Its tick
    ages, reads, scales and publishes, or raises `ReadFailed`;
  - `state.cpp` holds the sample bookkeeping and the calibration codec,
    shared with `imu.mock` (`mod_mock/src/modules.cpp`).
- **The contract** is in [docs/protocol/imu.md](../../docs/protocol/imu.md):
  - the type is `realtime: forbidden`;
  - `InitFailed` blocks ARM, `ReadFailed` is a latched warning;
  - a sensor reset needs a reboot;
  - calibration and divisors are persistent params.
- **`bus.i2c`** (`mod_bus/src/bus_i2c.cpp`) owns the unit, pins, clock and
  timeout, and one address table:
  - valid addresses are 0x08–0x77 except 0x39
    (`priv_include/hardware_bus_logic.hpp`);
  - `attachRegisters(address, bytes)` budgets one 1-byte register selection
    and `bytes` read per tick;
  - the bus raises `BusOverloaded`, which blocks ARM, when the attached
    estimates exceed half the remaining period. An estimate is
    `9·(tx+rx+2)+3` bits plus 130 µs.
- **Backends:** the S3 uses the IDF 5.5.2 `i2c_master` driver, with waits
  rounded up to 10 ms ticks plus one. The H723 uses its own interrupt-driven
  I2C v2 driver at 100–400 kHz.
- **Consumers:**
  - no firmware controller consumes the IMU;
  - the ROS plugin maps `orientation.*`, `angular_velocity.*` and
    `linear_acceleration.*` to `quaternion.*`, `gyro.*` and `accel.*` by
    name (`host/ros/drivelink_hardware/README.md`);
  - it refuses only items that don't exist.
- **Saved layouts drop unknown type ids** on the next SAVE
  (`firmware/components/core/README.md`, boot step 2).
- **Descriptor overrides** are per board and type, never per instance.

## 2. The combined type `imu.i2c` (D-3, D-4, D-8)

- **Identity.** Type 48 keeps its id and every item id. It is renamed from
  `imu.bno055` to `imu.i2c`, and its diagnostic source is renamed with it.
- **New params:**
  - `model` (param id 102, I2): an enum, `bno055` (the default) and
    `mpu6050` from I3, `reboot_required`;
  - the MPU6050 items: gyro range, accel range, DLPF, sample-rate divider
    (`reboot_required`, D-15), gyro bias and accel offset (live, D-13).

  New items take free ids: params from 103 (102 is `model`), signals from
  288, actions from 774. The MPU6050's params (D-32) are 103
  `mpu6050.gyro_range`, 104 `mpu6050.accel_range`, 105 `mpu6050.dlpf`,
  106 `mpu6050.sample_rate_div`, 107–109 `mpu6050.gyro_bias_x/y/z` and
  110–112 `mpu6050.accel_offset_x/y/z`. The fusion's settings (D-50) are
  113 `fusion.gain` and 114 `fusion.accel_rejection`, live. Param ids 1, 2, 4, 5 and 7 are
  retired only in a YAML comment today; I2 adds `retired: true` entries
  for them so the generator refuses their reuse.
- **`address`** widens to 40–105 (0x28–0x69) in I2 (D-28). `start()`
  checks it against the model before any bus access and fails
  `InitFailed` at the bus stage (2, the address in arg1) otherwise: the
  BNO055 accepts 0x28 and 0x29, the MPU6050 (I3) 0x68 and 0x69.
- **Items of the other model:**
  - params are stored and ignored;
  - actions are refused with the new wire Detail `WrongModel` before any
    bus access;
  - item descriptions name the model they apply to.
- **Signals:** unchanged. The MPU6050 fills `accel.*`, `gyro.*`,
  `temperature` (i32 °C, rounded like the BNO055), `valid`,
  `sample_age_us`, `sample_count` and `available`, and from I6 the Euler,
  quaternion, gravity and linear acceleration signals.
- **`available` gains bit 9, "yaw relative":**
  - set by the MPU6050 model with bits 0–3 (Euler, quaternion, linear
    acceleration, gravity) from its first sample (I6, D-45), so its
    `available` is `0x2BF`;
  - magnetometer and calibration-status bits stay unset for the MPU6050.
- **Frames.** Both models publish in their native sensor frame, documented
  per model in `imu.md`. Mounting belongs to the host (TF) (D-14). The
  MPU6050's Euler angles are right-handed Z-Y-X, unlike the BNO055's (D-47).

## 3. Code structure (D-7)

- **I1 moves the parts both models need into shared code**, and the BNO055
  module uses it. The split (D-26): the I2C register client goes into
  `mod_bus` (`mod_bus/i2c_register_client.hpp`), and the sample status and
  divisors go into their own files in `mod_imu_bno055`, which I2 renames.
  - The register-bus adapter: a register write prefixed in one fixed
    buffer, and a register-select read.
  - The I2C client start sequence: resolve the `bus.i2c` ref, attach the
    address with its budget, initialize, run one startup recovery and
    retry, and detach on failure, reporting `InitFailed` with a stage.
  - The sample bookkeeping: valid, age, count and available; publishing a
    complete sample at the read's midpoint; raising and clearing
    `ReadFailed`.
  - The per-axis divisor binding and application.
- **The I2 layout (D-27).** The component becomes `mod_imu_i2c`. One
  abstract `Model` interface (read budget, accepted addresses, init with
  its stage, whether the tick samples, sample read, availability, actions)
  is built from `model` once in `start()` by `makeModel`, which also takes
  the instance id for the model's diagnostics. The published sample keeps
  the BNO055's layout (`mod_imu_i2c::Sample` aliases `bno055::Sample`),
  which holds every signal of the type. The module keeps the bus client,
  `SampleStatus`, the divisors, publishing and `ReadFailed`. The BNO055
  lives in `bno055/` (`mod_imu_i2c::bno055`); I3 adds the MPU6050 beside
  it in `mpu6050/`.
- **I3.** The publishing moves out of `module.cpp` into
  `SamplePublisher` (`publisher.hpp`), which turns the model's
  `ReadOutcome` into a published, kept or invalidated sample and owns the
  divisors. `State` derives from `bno055::State` and adds the MPU6050's
  params, so every instance binds both models' params.
- **The BNO055 calibration codec** stays BNO055-specific.

## 4. MPU6050 model (D-1, D-9, D-12, D-15, D-16, D-18)

- **`start()`:**
  - a device reset with its settling delay (only in `start()`);
  - strict WHO_AM_I = 0x68 (D-12). Otherwise `InitFailed` at the identity
    stage, with the value read in arg1;
  - wake with the PLL on the gyro X reference;
  - write range, DLPF and divider from the params, choose what enters the
    FIFO, then read the config back. A mismatch fails at the config stage. A
    sample rate above 1 kHz fails first, at stage 7 (D-58).
- **Each tick** reads the FIFO ([section 5](#5-sampling-and-the-fifo-d-9-d-17)):
  - the model converts to m/s², rad/s and °C, applies offsets and then
    divisors, flags saturated raw values (±32767, −32768) and publishes the
    newest sample;
  - the DLPF default sits below half the default sample rate.
- **Recovery (D-16, D-34):**
  - triggers: a stall, a config readback that doesn't match, 3 ticks with a
    failed transfer and no sample between them, or 3 ticks in a row whose FIFO
    count isn't whole frames. The readback is an extra transfer about once a
    second, alternating 0x19–0x1C and USER_CTRL with PWR_MGMT_1 (D-59);
  - the stall time is derived from the configuration and the loop:
    T_stall = max(50 ms, 3·max(T_sample, T_tick) + 2·T_tick), judged only
    on a tick that found no frame in the FIFO, so late ticks raise no false
    stall;
  - the tick then reinitializes as a state machine, one register write per
    tick, with no sleeps;
  - the steps are reset, 100 ms, wake with PLL X, a 4-byte config write,
    the FIFO sources, readback, and a 50 ms settle; samples stay invalid until the settle,
    measured on `nowUs` timestamps, has passed, and a failed attempt
    retries after 1 s;
  - `Reinit` counts each attempt, and `Stalled` latches while no fresh
    data arrives.
- **Saturation (D-35):** a raw axis at +32767 or −32768 counts
  `Saturated` once per sample; the sample stays valid.
- **The model interface in I3:** `readSample` gets the tick's time and
  period and returns `Fresh`, `NoNewData`, `NotReady` or `Failed`; `init`
  reports arg1 with the stage (the WHO_AM_I value for stage 5).
- **Diagnostics (D-18):** `InitFailed` stages, `ReadFailed`,
  `ActionFailed`, `Reinit`, `FifoOverflow` (I7), `Saturated` and
  `Stalled`. No new ARM gate (D-19).
  - Type 48's existing stages keep their meanings: 2 bus reference or
    address claim, 3 BNO055 identity and config, 4 calibration restore.
  - The MPU6050 takes new numbers: 5 identity (arg1 the WHO_AM_I value
    read), 6 config readback and 7 sample rate (arg1 the rate in Hz).
- **Calibration (D-13):**
  - the existing gyro and accel divisors apply to both models. They live in
    the shared `State`, so the MPU6050 fuses the divided values (D-49);
  - the MPU6050 gyro bias and accel offset are params, applied in firmware;
  - the paused `calibrate_gyro_bias` action (D-61) averages while the sensor
    is stationary, refuses on motion, and stages its result for SAVE like
    `calibration_read`. It changes the divider for 0.85 s and writes the
    configuration back; the next tick restarts the FIFO.

## 5. Sampling and the FIFO (D-9, D-17)

I3 read one point sample per tick; I7 reads the FIFO.

- **A tick** reads FIFO_COUNT, then every whole 14-byte frame, at most 7 per
  transfer: a longer read can't finish within the default bus timeout at
  100 kHz. A count that isn't whole frames is read once more in the same tick.
- **Fusion** takes every frame with its own time step, and the newest is
  published with its age (D-60).
- **Sample times.** The newest frame's time advances by the sample period per
  frame, held after the last count and within one period before this one.
- **Overflow:** a count above 1010 bytes, with no room for another frame. It is
  counted and the FIFO restarts. A loop slower than 72 sample periods overflows
  every time, so it never publishes (`imu.md` says so).
- **A restart** is three writes to USER_CTRL (0x00, 0x04, 0x40), because
  FIFO_RESET works only while FIFO_EN is 0.
- **Budget:** a client's budget is transfers and bytes per tick, and it can
  change while running (D-62).
- **Bus time at 400 kHz** [estimates, repo formula]:

  | Read | Time per tick |
  |---|---|
  | BNO055 54-byte burst | ≈ 1.42 ms |
  | FIFO at 1 kHz on a 100 Hz loop: the budget, 11 frames, count and readback | ≈ 4.2 ms |
  | FIFO at the default 200 Hz on a 100 Hz loop: the budget, 3 frames, count and readback | ≈ 1.7 ms |

## 6. Fusion (D-10, D-11)

- **A sensor-independent pure component** wraps x-io Fusion: per-instance
  state, the 6-axis update, float.
- **Vendoring:**
  - x-io Fusion goes in `vendor/` unmodified;
  - pinned in `vendor/MANIFEST` (tag, commit, SHA-256 per file);
  - listed in both targets' `notices.json`, and in the host's and the GUI's,
    because vdev links it (D-53).
- **The MPU6050 model** feeds it each sample (every FIFO sample)
  and publishes quaternion, Euler, gravity and linear acceleration, with
  `available` bit 9 set.
- **The filter** (`imu_fusion::OrientationFilter`):
  - starts with the tilt of the first accel sample and yaw 0, then runs the
    library's 3 s high-gain ramp (D-45);
  - after a reinit, or a gap longer than the stall time, takes the tilt from
    the accel again, with the heading nearest to the last orientation (D-48);
  - restarts the ramp when a raw gyro axis is saturated, keeping the yaw.
    The model passes that flag, because the library's own limit would see
    the values after bias and divisor;
  - ignores the accel beyond `fusion.accel_rejection` for up to 5 s (D-50).
- **Yaw** is relative and drifts with residual gyro bias, which also tilts
  the result by 2° per °/s at the default gain (D-46). `imu.md` says so, and
  bringup's `imu_yaw_relative:=true` sets the orientation covariance
  accordingly (D-51).
- **Cost.** Expected to be small next to the I2C read [estimate]; I6
  and I7 measure the size delta, I9 the sensor loop's `max_run_us` (D-63).

## 7. Facts and sources

**Verified during planning:**

| Fact | Source |
|---|---|
| The MPU-6050 is end-of-life; TDK recommends the ICM-42670-P | [TDK MPU-6050](https://adm.invensense.tdk.com/mpu-6050-six-axis-gyro-accelerometer), [TDK](https://adm.invensense.tdk.com/mpu-6050-not-new-design) |
| I2C fSCL up to 400 kHz | PS-MPU-6000A-00 rev 3.3 §6.7 |
| Reset values PWR_MGMT_1 = 0x40 (sleep) and WHO_AM_I = 0x68 | RM-MPU-6000A-00 rev 4.0 §3 (Register Map) |
| Gyro ±250/500/1000/2000 °/s at 131/65.5/32.8/16.4 LSB/(°/s); a burst read of the sensor registers returns one sampling instant | RM rev 4.0 §4.4 (Register 27) and §4.20 (Registers 67–72) |
| WHO_AM_I holds bits [6:1], default 0x68, and does not reflect AD0 | RM rev 4.0 §4.34 (Register 117) |
| DMP, auxiliary I2C master and bypass mux for a third-party magnetometer | PS rev 3.3 §7.6 and §7.13 |
| eMD 6.12 licence: proprietary, non-sublicensable, InvenSense products only, confidential, indemnity | [License.txt (modm-io copy)](https://github.com/modm-io/Invensense-eMD/blob/master/License.txt) |
| I2Cdevlib: MIT wrapper, static `I2Cdev::readTimeout`, Arduino transports | [i2cdevlib](https://github.com/jrowberg/i2cdevlib) |
| Linux `inv_mpu6050` is GPL-2.0-only; Zephyr `mpu6050` is Apache-2.0; esp-bsp `mpu6050` is Apache-2.0 on the legacy `driver/i2c.h` | [Linux](https://github.com/torvalds/linux/blob/master/drivers/iio/imu/inv_mpu6050/inv_mpu_core.c), [Zephyr](https://github.com/zephyrproject-rtos/zephyr/blob/main/drivers/sensor/tdk/mpu6050/mpu6050.c), [esp-bsp](https://github.com/espressif/esp-bsp/blob/master/components/mpu6050/mpu6050.c) |
| x-io Fusion: MIT; per-instance `FusionAhrs`; 6-axis update; float; v1.3.4 (2026-12-01) | [Fusion](https://github.com/xioTechnologies/Fusion) |
| The original x-io Madgwick code is GPL | [arduino-libraries/MadgwickAHRS](https://github.com/arduino-libraries/MadgwickAHRS) |

The datasheet rows come from PS rev 3.3 and RM rev 4.0 excerpts bound into a
third-party course PDF
([copy](https://www.mech.tohoku-gakuin.ac.jp/rde/contents/sendai/mechatro/archive/DigiSense13/Datasheet.pdf));
the TDK copies returned HTTP 503. I3 rechecks them against the latest
revisions.

**Checked in I3** (workflow.md, Facts to check, and phase-i3.md step 0).
TDK's own copies can't be fetched from the cloud session. PS rev 3.4 was
read from a third-party copy
([mikrocontroller.net](https://www.mikrocontroller.net/attachment/236856/MPU-6050.pdf),
PS-MPU-6000A-00 rev 3.4, 08/19/2013). No copy of RM rev 4.2 could be
fetched; the register rows below come from RM rev 4.0
([parallax copy](https://forums.parallax.com/uploads/attachments/65170/100077.pdf),
RM-MPU-6000A-00 rev 4.0, 03/09/2012), with rev 3.2 for one sentence.

| Fact | Source |
|---|---|
| Accel ±2/4/8/16 g at 16384/8192/4096/2048 LSB/g | PS 3.4 §6.2; RM 4.0 §4.18 (Registers 59–64) |
| Gyro ±250/500/1000/2000 °/s (FS_SEL 0–3), AFS_SEL 0–3 = ±2/4/8/16 g | RM 4.0 §4.4, §4.5 |
| Temperature °C = TEMP_OUT/340 + 36.53 (340 LSB/°C, −521 LSB at 35 °C) | RM 4.0 §4.19 (Registers 65–66); PS 3.4 §6.3 |
| Sample rate = gyro output rate / (1 + SMPLRT_DIV); gyro output 8 kHz with DLPF_CFG 0 or 7, 1 kHz otherwise; accel output 1 kHz | RM 4.0 §4.2 (Register 25); PS 3.4 §6.6 |
| DLPF (DLPF_CFG 0–6): accel 260/184/94/44/21/10/5 Hz, delay 0/2.0/3.0/4.9/8.5/13.8/19.0 ms; gyro 256/188/98/42/20/10/5 Hz, delay 0.98/1.9/2.8/4.8/8.3/13.4/18.6 ms; 7 reserved (8 kHz) | RM 4.0 §4.3 (Register 26) |
| 1024-byte FIFO | PS 3.4 §7.17 |
| FIFO_EN (0x23): bit 7 temperature, 6–4 gyro X/Y/Z, 3 accel; data enters at the sample rate, in register order | RM 4.0 §4.7 (Register 35), §4.33 |
| USER_CTRL (0x6A): bit 6 FIFO_EN; bit 2 FIFO_RESET resets the buffer while FIFO_EN is 0 and clears itself | RM 4.0 §4.29 (Register 106) |
| FIFO_COUNT_H/L (0x72, 0x73): the bytes in the FIFO; reading the high byte latches both | RM 4.0 §4.32 (Registers 114, 115) |
| FIFO_R_W (0x74): on overflow the oldest data is lost; an empty FIFO returns the last byte again | RM 4.0 §4.33 (Register 116) |
| Gyro start-up: ZRO settles to ±1 °/s of final within 30 ms from power-on (DLPF_CFG 0); no figure from sleep | PS 3.4 §6.1 |
| INT_STATUS bits clear only when INT_STATUS is read while INT_RD_CLEAR = 0; reset value 0x00 | RM 4.0 §4.15 (Register 55), §3 |
| DATA_RDY_INT "sets to 1 when a Data Ready interrupt is generated" and clears after INT_STATUS is read; DATA_RDY_EN "enables the Data Ready interrupt, which occurs each time a write operation to all of the sensor registers has been completed" | RM 4.0 §4.16, §4.17 (Registers 56, 58); RM 3.2 §4.22 |
| A burst read of the sensor registers reads one sampling instant | RM 4.0 §4.18–§4.20 |
| DEVICE_RESET resets every register to its default and clears itself when the reset is done; registers reset to 0x00 except PWR_MGMT_1 0x40 (sleep) and WHO_AM_I 0x68 | RM 4.0 §4.30 (Register 107), §3 |
| A gyro PLL clock is "highly recommended" over the internal oscillator (CLKSEL 1 = PLL with X gyro) | RM 4.0 §4.30 |
| Burst writes auto-increment the register address | PS 3.4 §9.3 |
| Self-test response: −14 % to +14 % relative to factory trim, gyro and accel | PS 3.4 §6.1, §6.2 |
| Axes of sensitivity and polarity of rotation: a figure with the pin 1 mark, no text | PS 3.4 §7.1, §11.1 |

**Left unchecked in I3:**
- the 100 ms wait after DEVICE_RESET: rev 4.0 gives no time (the bit
  clears itself when done); rev 4.2 couldn't be fetched;
- the axes figure, which the text copy can't show: B0 checks it against
  the breakout's silkscreen and a tilt at rest;
- any rev 4.2 change to the rows above.

**Not stated, so relied on only in simulation until I9:**
- a burst read at 0x74 stays on that register;
- the count reads full after an overflow.

**Added in I4** for the BNO055 register model in `i2c_sim` (the driver
already relied on the rest). Bosch's own PDF wasn't fetched; the rows come
from the text of BST-BNO055-DS000-12 (rev 1.2, November 2014) as
[DigiKey hosts it](https://www.digikey.ch/fr/htmldatasheets/production/1833949/0/0/1/bno055-datasheet.html),
whose register descriptions from §4.3.54 on are cut off.

| Fact | Source |
|---|---|
| UNIT_SEL bit 0 accel m/s² or mg, bit 1 gyro dps or rps, bit 2 Euler degrees or radians, bit 4 temperature °C or °F, bit 7 Windows or Android orientation | DS000-12 §3.6.1 (Table 3-11), §3.6.2 |
| Accel 1 m/s² = 100 LSB or 1 mg = 1 LSB; magnetometer 1 µT = 16 LSB; gyro 1 dps = 16 LSB or 1 rps = 900 LSB; Euler 1° = 16 LSB or 1 rad = 900 LSB; quaternion 1 = 2^14 LSB; temperature 1 °C = 1 LSB, and 2 °F = 1 LSB as the text extraction reads it | DS000-12 Tables 3-17, 3-19, 3-22, 3-29, 3-31, 3-37 |
| Sensors per operating mode (CONFIG none; ACCONLY, MAGONLY, GYROONLY, ACCMAG, ACCGYRO, MAGGYRO, AMG; fusion IMU, COMPASS, M4G, NDOF_FMC_OFF, NDOF) | DS000-12 Table 3-3; the model follows the driver's `modeAvailability`, which has M4G on accel and magnetometer |
| Start-up to CONFIG 400 ms; reset to normal mode 650 ms; CONFIG to a mode 7 ms, back 19 ms | DS000-12 Table 0-2, Table 3-6 |
| A reset by POR, nRESET or RST_SYS in SYS_TRIGGER starts in CONFIG with the registers at their defaults, on page 0 | DS000-12 §3.2, §4.2 |
| RST_SYS is SYS_TRIGGER (0x3F) bit 5 (0x20) | not in the extracted text; the `bno055` Rust crate's `regs.rs` ([docs.rs](https://docs.rs/crate/bno055/0.3.4/source/src/regs.rs)) |

**Not checked in I4:** the register reset values (the model powers on with
every register 0 except CHIP_ID, as the native tests' fake did) and the
CALIB_STAT bit layout (the model sets all four fields, 0xFF).

## 8. Simulation and the mock (D-5, D-23)

- **Why.** The host tests need an IMU on vdev: the GUI calibration panel,
  the ROS harness and integration tests, `imu_smoke.py`,
  `installed_gui_smoke.py`, `ros_state_check.py --mock` and conformance.
  Today that is `imu.mock`, which tests the contract and plumbing but no
  driver or bus code.
- **How (I4).** vdev registers the real `bus.i2c` and `imu.i2c`:
  - `bus_master` is header-only in native builds today, and only the native
    tests implement it (`fake_bus_master.cpp`). I4 adds a vdev
    implementation of `bus_master::I2cMaster` (and the pin checks `bus.i2c`
    needs) that hosts register devices by address;
  - the register models move out of the tests into a library that vdev and
    the native tests share: the BNO055 model from
    `firmware/test/native/tests/fake_imu_bus.cpp` and I3's MPU6050 model;
  - the models produce plausible motion, and faults (NACK, timeout, a held
    line, a sensor reset) are injected through vdev-only hooks, not device
    params;
  - no descriptor changes. `bus.sim` is not involved: the IMU's `bus` ref
    accepts only `bus.i2c` (`docs/protocol/definitions.md`, wiring params)
    and `bus.sim` has no register interface;
  - conformance moves `bus.i2c` and `imu.i2c` off vdev's unregistered list.
- **The I4 layout (D-39 to D-43).**
  - The models, an address-keyed register bus with its fault hooks and one
    motion source live in `firmware/components/i2c_sim/`, a native-only
    component. vdev's `bus_master` I2C implementation is in
    `host/vdev/src/`; the native tests keep `fake_bus_master` and install
    the same models through thin adapters (D-39).
  - Every unit vdev opens hosts a BNO055 at 0x28 and 0x29 and an MPU6050
    at 0x68 and 0x69. They follow a deterministic yaw of 0.1 rad/s about
    +z with gravity on +z, and keep their state across REBOOT (D-40).
  - The BNO055 model's CALIB_STAT is 0 until its offsets are written in
    CONFIG mode, then 0xFF (D-41).
  - The faults and the motion are `--scenario-file` actions: `i2c-fail`,
    `i2c-unplug`, `i2c-replug`, `imu-reset`, `i2c-hold` and `imu-motion`
    (D-42).
  - As built in I4: the sensors run on a monotonic process clock, not the
    core's `nowUs`, because the boot clock restarts at REBOOT and the
    sensors keep running through it. vdev's sleeps are real, so it
    doesn't forward them to the models (in the native tests the fake bus
    master still does, on simulated time). A model's own error other than
    a timeout reaches `bus.i2c` as a NACK.
  - I4 moves the GUI calibration panel's live test, the ROS harness and
    integration tests, `imu_smoke.py`, `installed_gui_smoke.py`,
    `ros_state_check.py --mock` and conformance. The guide's screenshot
    scenarios, the HIL `test_imu_mock` and the synthetic `imu.mock`
    snapshots wait for I5; an `mpu6050` GUI shell test is I8's, an
    `mpu6050` ROS check on vdev I6's (D-43).
- **I5 retires `imu.mock`.** Type id 114 stays reserved: the generator
  refuses a retired type's id and name (D-54). Its GUI panel alias goes.
  `fusion.mock`'s IMU source targets any f32 signal and stays, and
  `fusion.mock` takes the mock's place as the sensor-loop instance in tests
  that need no IMU (D-55, D-56). Mock IMU runs on a bare board end; the bare
  board uses a real sensor.

## 9. Host (D-20)

- **The calibration panel** moves with the type name (`imu.i2c`). It shows
  its BNO055 content for model `bno055` (or no `model` param), the MPU6050
  panel for `mpu6050` (I8), and a short note otherwise.
- **The calibration file (D-29)** stays version 1: export writes `"type":
  "imu.i2c"` and `"model": "bno055"`, and import also accepts a legacy
  `"type": "imu.bno055"` file as model `bno055`.
- **The MPU6050 panel** (I8, D-64 to D-67) shows the orientation and runs
  `calibrate_gyro_bias` after an inline step that asks whether the robot
  stands still. It reads the bias from the node map's `numberParams`, and
  shares its orientation and last-operation cards with the BNO055 panel.
- **libdrivelink, the CLI and the agent need no type-specific code.**
  `WrongModel` joins the generated detail names.
- **ROS (D-31, I3).** `imu_sensor_broadcaster` takes its orientation
  covariance only from a static param, so orientation is declared per
  sensor and checked. The plugin's sensor param `orientation` is
  `required` (the default: activation and `read()` fail on a valid sample
  without `available` bit 1) or `unknown` (the identity quaternion).
  Bringup's `imu_orientation:=false` sets `unknown` and the broadcaster's
  `static_covariance_orientation[0] = -1`. This covers BNO055
  modes without fusion (and covered the MPU6050 before I6), which would
  otherwise publish the default quaternion with `valid` true.
- **ROS (D-51, I6).** The MPU6050 passes `required`. Bringup's
  `imu_yaw_relative:=true` sets a static covariance with a small roll and
  pitch variance and a very large yaw variance.

## 10. Testing and qualification

- **Native:**
  - shared-component tests;
  - an MPU6050 register model with fault injection: NACK, timeout, a wrong
    ID, sleep after reset, saturation, a sensor that stops sampling, FIFO
    overflow, a FIFO read that fails part way and stray FIFO bytes;
  - driver and module tests over the real `bus.i2c`;
  - fusion accuracy against synthetic motion: static tilt, a constant
    rate, a bias step;
  - the BNO055 tests unchanged through I1 and I2.
- **Bare board, S3 and H723:** a missing sensor gives `InitFailed` and ARM
  is refused, for both models.
- **Real breakout (D-21):**
  - identity, live samples, recovery after unplugging it, and range and
    divisor checks;
  - I9 checks the FIFO, the bias action and timing (D-63);
  - no board means a file in `plans/hardware-checks/`.
- **Size and timing:** firmware size delta and the sensor loop's
  `max_run_us` in I3 and I9; I6 and I7 have only the size delta (D-52, D-63).
