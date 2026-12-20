# mod_imu_bno055

| Source | Responsibility |
|---|---|
| [Module lifecycle](src/module.cpp) | Binds instance storage, restores calibration, publishes samples and dispatches paused actions. Its table of [axis divisors](include/mod_imu_bno055/divisors.hpp) binds and applies the per-axis measurement divisors. |
| [Register driver](src/driver.cpp) | Implements sensor initialization, mode transitions, burst reads and calibration over the [bus interface](include/mod_imu_bno055/bus.hpp), an alias of `mod_bus::RegisterDevice` until I2. |
| [Sample state and calibration codec](src/state.cpp) | Shared by the physical module and the virtual device’s [mock IMU](../mod_mock/src/modules.cpp). The state composes the model-independent [sample status](include/mod_imu_bno055/sample_status.hpp): validity, age, count, availability, the read midpoint and `ReadFailed`. |
| [Register client](../mod_bus/include/mod_bus/i2c_register_client.hpp) | In `mod_bus`: adapts the register driver to the same-loop [`bus.i2c` register interface](../mod_bus/include/mod_bus/i2c_registers.hpp) on the S3 and H723, and runs the start sequence. Native tests run the real bus over a fake master and [sensor registers](../../test/native/tests/fake_imu_bus.cpp). |

## Bus ownership and timing

Each instance resolves its `bus.i2c` ref and claims its configured address on the bus. The bus owns the controller, pins, clock, timeout and handles. The IMU initializes the sensor, restores saved calibration, then selects the startup mode. If a bus fault interrupts this sequence, the IMU requests recovery and retries initialization once if the bus recovers. Startup failure rolls back the address claim. A reference to a different bus type fails layout validation. An unset reference or duplicate address reports `InitFailed` at the bus stage with the requested address.

The IMU samples during the normal tick, before its same-loop consumers. Its bus reserves one register selection and 54 read bytes per tick alongside aux transfers. The configuration caller accesses the driver only after the loop acknowledges a paused action. A loop that hosts `link.aux` refuses these actions while armed.

At the firmware’s 100 Hz FreeRTOS tick rate, the master rounds a requested 10–20 ms timeout to 20–30 ms per driver wait. A transfer can span several waits, so that value cannot serve as a deadline for the whole tick.

## Sample publication

A tick reads one 54-byte burst into temporary storage. Only a complete, healthy read publishes new measurements, timestamped at the midpoint of the read interval. On failure, the previous measurements remain, validity clears, age advances and the instance raises its read-failure diagnostic. The next successful publication clears that diagnostic. CONFIG mode skips sampling and clears validity and availability.

Before publishing, the module applies each instance's live measurement divisors to the decoded gyro, accelerometer, linear acceleration, gravity, magnetometer and temperature. Fused orientation comes directly from the sensor. SAVE persists the divisors with the instance configuration. See [measurement scaling](../../../docs/protocol/imu.md#measurement-scaling) for the parameter contract.

See the [IMU contract](../../../docs/protocol/imu.md) for signal conventions and calibration persistence, the [native module tests](../../test/native/tests/test_imu_modules.cpp) for register sequencing and fault injection, and the [host smoke procedure](../../../host/README.md#imu-smoke-f6) for hardware checks.
