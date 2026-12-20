# mod_imu_i2c

The `imu.i2c` module type (type 48): one I2C IMU whose `model` param selects
the sensor driver. The BNO055 is the only model so far; the MPU6050 joins in
imu_i2c I3. See the [IMU contract](../../../docs/protocol/imu.md) for the items,
signals and calibration.

| Source | Responsibility |
|---|---|
| [Module lifecycle](src/module.cpp) | Binds instance storage, builds the model, checks the address against it, starts the [register client](../mod_bus/include/mod_bus/i2c_register_client.hpp), publishes samples and dispatches actions to the model. Its table of [axis divisors](include/mod_imu_i2c/divisors.hpp) binds and applies the per-axis measurement divisors. |
| [Model interface](include/mod_imu_i2c/model.hpp) | `Model`, one per sensor model, and the factory `makeModel`. |
| [Sample status](src/sample_status.cpp) | Model-independent: validity, age, count, availability, the read midpoint and `ReadFailed`. |
| [BNO055 model](src/bno055/model.cpp) | `mod_imu_i2c::bno055::Bno055`: the addresses 0x28 and 0x29, init with calibration restore, the sample read, mode availability and the calibration and mode actions. |
| [BNO055 register driver](src/bno055/driver.cpp) | Sensor initialization, mode transitions, burst reads and calibration over `mod_bus::RegisterDevice`. |
| [BNO055 sample state and calibration codec](src/bno055/state.cpp) | The published sample and the signal bindings of type 48, shared by the physical module and the virtual device's [mock IMU](../mod_mock/src/modules.cpp). |

## The model interface

`model.hpp` declares `Model`. The module builds one in `start()` from the
`model` param (setup allocation) and keeps the shared parts: the bus client,
`SampleStatus`, the divisors, publishing and `ReadFailed`. A model provides:

- `sampleBytes()`: the bytes one tick reads, for the bus's per-tick budget;
- `addressValid(address)`: the 7-bit addresses its sensor answers at;
- `init(stage)`: the start sequence's init, setting `stage` to the
  `InitFailed` stage of the step that failed (BNO055: 3 identity and config,
  4 calibration restore);
- `sampling()`, `readSample(sample)` and `availability()`: whether the tick
  reads, the read, and the published `available` bits;
- `runAction(id, in, out)`: its actions.

No call allocates. The published sample and the signal state keep the
BNO055's layout (`mod_imu_i2c::Sample` and `State`), which holds every signal
of the type; a model fills the parts it measures.

### Adding a model (I3)

1. Add its value to `model` in `protocol/defs/imu.i2c.yaml` and to `ModelId`.
2. Put its code in `include/mod_imu_i2c/<model>/` and `src/<model>/` under
   `mod_imu_i2c::<model>`, with a class derived from `Model`.
3. Return it from `makeModel`, list its sources in `CMakeLists.txt` and the
   H723 target's source list, and add its native tests.

## Bus ownership and timing

Each instance builds its model, then checks its address against the model
before any bus access: an address the model doesn't accept reports `InitFailed`
at the bus stage (2) with the address. It then resolves its `bus.i2c` ref and
claims the address on the bus. The bus owns the controller, pins, clock, timeout
and handles. The BNO055 initializes the sensor, restores saved calibration, then
selects the startup mode. If a bus fault interrupts this sequence, the IMU
requests recovery and retries initialization once if the bus recovers. Startup
failure rolls back the address claim. A reference to a different bus type fails
layout validation. An unset reference or duplicate address reports `InitFailed`
at the bus stage with the requested address.

The IMU samples during the normal tick, before its same-loop consumers. Its bus
reserves one register selection and the model's read bytes per tick (54 for
the BNO055) alongside aux transfers. The configuration caller accesses the
driver only after the loop acknowledges a paused action. A loop that hosts
`link.aux` refuses these actions while armed.

At the firmware's 100 Hz FreeRTOS tick rate, the master rounds a requested
10–20 ms timeout to 20–30 ms per driver wait. A transfer can span several
waits, so that value cannot serve as a deadline for the whole tick.

## Sample publication

A tick reads one burst into temporary storage (54 bytes for the BNO055). Only
a complete, healthy read publishes new measurements, timestamped at the
midpoint of the read interval. On failure, the previous measurements remain,
validity clears, age advances and the instance raises its read-failure
diagnostic. The next successful publication clears that diagnostic. BNO055
CONFIG mode skips sampling and clears validity and availability.

Before publishing, the module applies each instance's live measurement divisors
to the decoded gyro, accelerometer, linear acceleration, gravity, magnetometer
and temperature. The BNO055's fused orientation comes directly from the sensor.
SAVE persists the divisors with the instance configuration. See
[measurement scaling](../../../docs/protocol/imu.md#measurement-scaling) for the
parameter contract.

See the [native module tests](../../test/native/tests/test_imu_modules.cpp) for
register sequencing and fault injection, the
[model tests](../../test/native/tests/test_imu_i2c_model.cpp) for the model
setting and the address check, and the
[host smoke procedure](../../../host/README.md#imu-smoke-f6) for hardware checks.
