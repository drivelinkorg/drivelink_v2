# mod_imu_i2c

The `imu.i2c` module type (type 48): one I2C IMU whose `model` param selects the
sensor driver, the BNO055 or the MPU6050. The
[IMU contract](../../../docs/protocol/imu.md) has the items, signals and
calibration. Both main controllers and vdev register it.

| Source | Responsibility |
|---|---|
| [Module lifecycle](src/module.cpp) | Binds instance storage, builds the model, checks the address against it, starts the [register client](../mod_bus/include/mod_bus/i2c_register_client.hpp), runs the publisher each tick and dispatches actions to the model. |
| [Sample publisher](src/publisher.cpp) | Model-independent: turns the model's read outcome into a published sample, applies the per-axis [measurement divisors](include/mod_imu_i2c/divisors.hpp) and the temperature divisor, and raises and clears `ReadFailed`. |
| [Model interface](include/mod_imu_i2c/model.hpp) | `Model`, one per sensor model, the read outcome and init failure it reports, the instance `State` (both models' params, the fusion settings and the gyro and accel divisors) and the factory `makeModel`. |
| [Sample status](src/sample_status.cpp) | Model-independent: validity, age, count, availability, the read midpoint and `ReadFailed`. |
| [BNO055 model](src/bno055/model.cpp) | `mod_imu_i2c::bno055::Bno055`: the addresses 0x28 and 0x29, init with calibration restore, the sample read, mode availability and the calibration and mode actions; `calibrate_gyro_bias` answers `WrongModel`. |
| [BNO055 register driver](src/bno055/driver.cpp) | Sensor initialization, mode transitions, burst reads and calibration over `mod_bus::RegisterDevice`. |
| [BNO055 sample state and calibration codec](src/bno055/state.cpp) | The published sample and the signal bindings of type 48. |
| [MPU6050 configuration](src/mpu6050/config.cpp) | `mod_imu_i2c::mpu6050`: the range, DLPF and divider params as register bytes, LSB scales and the sample period; the bias and offset params. |
| [MPU6050 register driver](src/mpu6050/driver.cpp) | The register map, the start sequence (sample rate check, reset, identity, wake, config, FIFO sources, readback), the single steps reinit uses, the FIFO's level, restart and reads, and the decode of its 14-byte frames with saturation. |
| [MPU6050 model](src/mpu6050/model.cpp) | `Mpu6050`: the addresses 0x68 and 0x69, sampling through the FIFO with each sample's time, the stall time, the readback, the one-step-per-tick reinit, the orientation from every sample through [imu_fusion](../imu_fusion/README.md) and `calibrate_gyro_bias`; BNO055 actions answer `WrongModel`. |

## The model interface

`model.hpp` declares `Model`. The module builds one in `start()` from the
`model` param (setup allocation) and keeps the shared parts: the bus client,
`SampleStatus`, the divisors, publishing and `ReadFailed`. A model provides:

- `budget(period_us)`: the transfers and bytes of one tick, for the bus's
  per-tick budget. The module sets it again when the loop's period changes
  (imu_i2c/D-62);
- `addressValid(address)`: the 7-bit addresses its sensor answers at;
- `init(failure)`: the start sequence's init, filling `InitFailure` with the
  `InitFailed` stage of the step that failed and its arg1:
  - BNO055: 3 identity and config, 4 calibration restore;
  - MPU6050: 5 identity with the WHO_AM_I value read, 6 config readback, 7 a
    sample rate above 1 kHz;
- `sampling()` and `availability()`: whether the tick reads, and the
  published `available` bits;
- `readSample(tick, sample)`: the tick's read, given the tick's time and
  period (`TickInfo`). It returns a `ReadOutcome`: `Fresh` (publish the
  sample, measured at the time the model gives or else at the read's midpoint), `NoNewData` (keep the last sample, still valid), `NotReady`
  (no transfer error, but no valid data, such as during a reinit) or
  `Failed` (with the bus error);
- `runAction(id, in, out)`: its actions.

No call allocates. The published sample keeps the BNO055's layout
(`mod_imu_i2c::Sample`), which holds every signal of the type; a model fills
the parts it measures. `State` binds both models' params for every instance,
so another model's params are stored and ignored.

**A model without on-chip fusion** feeds an `imu_fusion::OrientationFilter` with
what gets published (imu_i2c/D-49): it applies `State`'s gyro and accel divisors
to a copy of the offset sample. The module still divides the sample itself, for
every model.

### Adding a model

1. Add its value to `model` in `protocol/defs/imu.i2c.yaml` and to `ModelId`.
2. Put its code in `include/mod_imu_i2c/<model>/` and `src/<model>/` under
   `mod_imu_i2c::<model>`, with a class derived from `Model`.
3. Return it from `makeModel`, list its sources in `CMakeLists.txt` and the
   H723 target's source list, and add its native tests.

## Bus ownership and timing

The bus owns the controller, pins, clock, timeout and handles.

**Start:**

1. Build the model and check the address against it before any bus access: an
   address the model doesn't accept reports `InitFailed` at the bus stage (2)
   with the address.
2. Resolve the `bus.i2c` ref and claim the address on the bus. A reference to a
   different bus type fails layout validation. An unset reference or duplicate
   address reports `InitFailed` at the bus stage with the requested address.
3. Initialize the sensor. The BNO055 then restores saved calibration and selects
   the startup mode.

If a bus fault interrupts this sequence, the IMU requests recovery and retries
initialization once if the bus recovers. Startup failure rolls back the address
claim.

**Running:**

- The IMU samples during the normal tick, before its same-loop consumers. Its bus
  reserves the model's transfers and bytes per tick alongside aux transfers: one
  read of 54 bytes for the BNO055, the FIFO reads below for the MPU6050.
- The configuration caller accesses the driver only after the loop acknowledges a
  paused action. A loop that hosts `link.aux` refuses these actions while armed.
- At the firmware's 100 Hz FreeRTOS tick rate, the master rounds a requested
  10–20 ms timeout to 20–30 ms per driver wait. A transfer can span several
  waits, so that value cannot serve as a deadline for the whole tick.

### MPU6050 orientation

- **Time step:** the frames of a tick share the time since the last sample
  (imu_i2c/D-60). The newest frame's time advances by the nominal sample period
  per frame, held between the last count and this one and within one period of
  this one. So a late tick keeps its samples, the loop's jitter stays out of the
  steps, and a sensor clock that runs fast or slow doesn't scale the turn.
- **Restart:** the first sample, one after a reinit or the bias action and one
  after a gap longer than the stall time re-level the filter; its heading lives
  as long as the instance (imu_i2c/D-48). A shorter gap, such as one overflow on
  a fast loop, is integrated with the next sample's rate.
- **Settings:** `fusion.*` are live and reach the filter with the next sample.
- What the signals mean is in the
  [contract](../../../docs/protocol/imu.md#mpu6050-orientation).

### MPU6050 timing and budget

- **A sampling tick** (imu_i2c/D-59) reads the 2-byte FIFO_COUNT, then every
  whole 14-byte frame, at most 7 per transfer so that one transfer also fits the
  bus's default timeout at 100 kHz. Once a second a readback of 4 config bytes,
  or of USER_CTRL and PWR_MGMT_1, comes on top. The budget reserves one period's
  frames plus one, the count and the readback.
- **At the defaults** (200 Hz, a 100 Hz loop, 400 kHz) that is 2 or 3 frames,
  about 1.7 ms of bus time reserved [estimate, unmeasured]. After a late tick
  the reads are longer, up to the FIFO's 72 frames. At 100 kHz the defaults
  reserve 5.6 ms, which raises `BusOverloaded` on a 100 Hz loop; the
  [contract](../../../docs/protocol/imu.md#model-mpu6050) says what fits.
- **A FIFO restart** takes a tick of its own with three 1-byte writes to
  USER_CTRL (off, reset, on), because the map resets the FIFO only while it is
  off. It follows the start, a reinit, an overflow, a failed FIFO read and the
  bias action.
- **A count that isn't whole frames** is read once more in the same tick, in case
  the sensor was writing a frame. Three such ticks in a row start a reinit.
- **A reinit step** is one 1- to 4-byte write or the 4-byte readback per tick.
- **It never sleeps in the tick:** start-up's 100 ms reset wait happens in
  `start()`, while reinit waits its 100 ms and 50 ms across ticks on `nowUs`
  timestamps.
- **The stall time** `max(50 ms, 3·max(T_sample, T_tick) + 2·T_tick)` is judged
  only on a tick that found no frame (imu_i2c/D-34).
- The checks with a real sensor, the loop's run time included, are in the
  [MPU6050 check](../../../plans/hardware-checks/mpu6050-breakout.md).

## Sample publication

- **Read.** A tick reads into temporary storage: one 54-byte burst for the
  BNO055, all the FIFO's samples for the MPU6050, which publishes the newest.
  Only a complete, healthy read publishes new measurements. They are timestamped
  at the midpoint of the read interval for the BNO055 and at the newest sample's
  own time for the MPU6050.
- **Failure.** The previous measurements remain, validity clears, age advances
  and the instance raises its read-failure diagnostic. The next successful
  publication clears that diagnostic.
- **BNO055 CONFIG mode** skips sampling and clears validity and availability.
- **Scaling.** Before publishing, the module applies each instance's live
  measurement divisors to the decoded gyro, accelerometer, linear acceleration,
  gravity, magnetometer and temperature. The MPU6050 subtracts its gyro bias and
  accel offset first and fuses the divided values. The BNO055's fused
  orientation comes directly from the sensor. SAVE persists the divisors with the instance configuration. The
  parameter contract is
  [measurement scaling](../../../docs/protocol/imu.md#measurement-scaling).

## Tests

- [Module](../../test/native/tests/test_imu_modules.cpp): register sequencing and
  fault injection.
- [Model setting](../../test/native/tests/test_imu_i2c_model.cpp): the setting,
  the address check and the publisher.
- MPU6050 [driver](../../test/native/tests/test_imu_mpu6050_driver.cpp) and
  [model](../../test/native/tests/test_imu_mpu6050.cpp): start, the FIFO, orientation, the
  stall sweep, recovery and the bias action.
- The register models these run against, with their fault hooks, live in
  [i2c_sim](../i2c_sim/README.md) (imu_i2c/D-39); the tests install them through
  `fake_imu_bus` and `fake_mpu6050`.
- The [virtual device](../../../host/vdev/README.md) runs this module over the
  same models, so the host's GUI, ROS, smoke and conformance tests exercise the
  real driver and bus code.
- Hardware: the [host smoke procedure](../../../host/README.md#imu-smoke).
