# i2c_sim

Simulated I2C sensors at register level (imu_i2c/D-39): an address-keyed
register bus with fault hooks, one motion source, and BNO055 and MPU6050
register models.

- Native only: [`native.cmake`](../native.cmake) builds it as
  `drivelink_i2c_sim` for the [virtual device](../../../host/vdev/README.md) and
  the native tests; no target build links it (under IDF it is an empty
  component).
- No test framework inside.

| Source | Responsibility |
|---|---|
| [Device](include/i2c_sim/device.hpp) | `i2c_sim::Device`, what a model offers a bus: a register write, a register-select read, a bus sleep, power-on and a spontaneous reset; the bus errors `kNack` (1) and `kTimeout` (2). |
| [Bus](include/i2c_sim/bus.hpp) | `i2c_sim::Bus`: up to 8 devices by 7-bit address, with [fault hooks](#bus-faults). |
| [Motion](include/i2c_sim/motion.hpp) | `i2c_sim::Motion` (imu_i2c/D-40): a constant yaw rate about +z (0.1 rad/s by default), gravity (9.80665 m/s²) on +z. `setRate` keeps the yaw continuous; `yaw(t)` is in [0, 2π). `noise` sets the sensors' [noise](#noise). |
| [Noise](include/i2c_sim/noise.hpp) | `i2c_sim::ImuNoise`, the errors of a sensor's samples, and `noiseBits`, random bits that depend only on seed, source and sample number. |
| [BNO055](include/i2c_sim/bno055.hpp) | `i2c_sim::Bno055`, page 0. |
| [MPU6050](include/i2c_sim/mpu6050.hpp) | `i2c_sim::Mpu6050`. |

## Bus faults

A transfer to an address without a plugged device NACKs, and a model's own error
other than a timeout reaches the master as a NACK. The hooks, by address:

- `failNext`: the next N transfers NACK or time out, N up to 1000.
- `unplug`/`replug`: replug powers the device on again.
- `reset`: a spontaneous reset.
- `hold`, a held line: every transfer times out and the master reads SDA low
  until `clearLines`.

## Time

Each model keeps its own time. By default it is simulated: the bus sleeps
(`Bus::sleep`, `Device::sleep`) add to it, and the MPU6050 also takes
`setTime`/`advance`. `useClock(clock)` adds a µs clock: a host whose sleeps
really pass, like vdev, uses a clock and doesn't forward its sleeps.

## Noise

`Motion::noise` (simulation/D-65) adds errors to the samples of every sensor on that motion, `scale` times these
figures. With `scale` 0, the default, the registers are exactly those of the motion.

| | MPU6050 (PS-MPU-6000A-00 3.2, tables 6.1, 6.2) | BNO055 (BST-BNO055-DS000 1.6, tables 0-2, 3-7) |
|---|---|---|
| Gyro noise | 0.005 (°/s)/√Hz, over the bandwidth that DLPF_CFG sets | 0.014 (°/s)/√Hz over 32 Hz |
| Accel noise | 400 µg/√Hz, over the same | 150 µg/√Hz over 62.5 Hz |
| Gyro offset | Constant, anywhere within ±20 °/s | Within ±1 °/s |
| Drift of the offset | ±0.32 °/s for a swing of ±1 K | ±0.015 °/s |

- **Assumed:** the temperature swing of 1 K and its length, 600,000 samples. No datasheet gives them.
- The errors depend on the seed, the sensor's `noise_id`, the axis and the sample number, not on when or how often the
  master reads.
- The BNO055's Euler angles, quaternion, magnetometer and gravity stay exact, and its calibration doesn't take the
  offset away.

## BNO055 model

It checks what the [BNO055 driver](../mod_imu_i2c/src/bno055/driver.cpp)
relies on and fails a transfer that breaks it, with its own code
(`kBadTiming`, `kBadMode`, `kOutOfRange`, `kConfigOnly`, `kWrongPage`):

- PAGE_ID (0x07) must be 0;
- OFFSETS (0x55), SIC (0x43), UNIT_SEL, PWR_MODE, TEMP_SOURCE and the axis
  map are written (offsets and SIC also read) only in CONFIG;
- an OPR_MODE (0x3D) write above 12, or between two non-CONFIG modes, is
  refused; after one, the sensor answers again 19 ms (into CONFIG) or 7 ms
  (out of it) later;
- SYS_STATUS (0x39) follows OPR_MODE: 0 in CONFIG, 5 in fusion modes (8–12),
  6 in non-fusion modes, unless a test set it to 1 (system error).

Power-on leaves every register 0 except CHIP_ID (0xA0). The fault fields
(`fail_read_reg`, `fail_write_reg`, `fail_transfer`, `error`), `regs`, the
transfer `trace`, `now_ms` and `bad_timing` are public for the native tests.

**With a `Motion` set** (vdev), a read first produces the outputs, so a test
without one sees only what it wrote:

- the 0x08–0x35 block follows the motion in the units UNIT_SEL selects (bit
  0 m/s² at 100 LSB or mg at 1 LSB; bit 1 °/s at 16 LSB or rad/s at 900 LSB;
  bit 2 degrees at 16 LSB or radians at 900 LSB; bit 4 °C or °F at 2 °F per
  LSB): accel (+1 g on z), magnetometer (a 20 µT horizontal and −40 µT
  vertical field turning with the yaw, 16 LSB per µT), gyro, Euler heading
  (the yaw; roll and pitch 0), quaternion (w, x, y, z at 2^14 LSB),
  linear acceleration (0), gravity, and the temperature (25 °C);
- only what OPR_MODE produces: the sensors of the mode (table 3-3, as
  `modeAvailability`), fusion outputs only in modes 8–12, the rest 0;
  CONFIG keeps the last outputs;
- CALIB_STAT (0x35) reads 0 after power-on or a reset and 0xFF (3 on all
  four) once the offsets have been written in CONFIG (imu_i2c/D-41); the offset and
  SIC registers read back what was written.

A SYS_TRIGGER (0x3F) write with RST_SYS (bit 5), or `spontaneousReset`,
returns the sensor to its power-on registers (CONFIG, CALIB_STAT 0); it
answers again 650 ms later, the driver's reset-to-CONFIG figure.

## MPU6050 model

The registers the [MPU6050 driver](../mod_imu_i2c/src/mpu6050/driver.cpp)
uses, a DEVICE_RESET back to sleep (PWR_MGMT_1 0x40), auto-increment, and
DATA_RDY at the configured output rate, which reading INT_STATUS clears
(RM rev 4.0 §4.17).

**The FIFO** (1024 bytes, RM rev 4.0 §4.7, §4.29, §4.32, §4.33) takes every
sample's enabled sensors in register order while USER_CTRL.FIFO_EN is set:

- reading FIFO_COUNT_H latches both count bytes; an empty FIFO reads its last
  byte again;
- a full FIFO loses its oldest bytes, so the frame boundaries move; no
  overflow interrupt is modelled;
- FIFO_RESET works only when FIFO_EN was already 0, and only a power cycle
  empties the FIFO otherwise, not a DEVICE_RESET: the strict reading of the
  map;
- a burst at FIFO_R_W stays on that register, which the map doesn't state
  (checked with a real sensor in imu_i2c I9).

Its fault hooks: `failNext`, a wrong `who_am_i`, `spontaneousReset`,
`stall_data_ready`, `corrupt`, `stick`, `failFifoRead` (part of the bytes
leave the FIFO, then the read fails), `strayFifoBytes`, `period_error_us` (the
sensor's clock runs slow or fast), `unplug` and `replug`; and observation: the
transfer trace, `samples()`, `fifoCount()`, `early()` (transfers within 100 ms
of a DEVICE_RESET) and `resets()`.

Its samples carry the raw `accel`, `gyro` and `temperature` fields the
native tests set (`before_sample` can change them for each sample), or, with a `Motion` set, the motion at the configured
FS_SEL and AFS_SEL ranges at 25 °C.

## Users

- vdev's I2C master (`host/vdev/src/i2c_master_sim.cpp`) gives each I2C
  unit of its board its own bus with a BNO055 at 0x28 and 0x29 and an MPU6050
  at 0x68 and 0x69 on one motion (imu_i2c/D-40), with the hooks as scenario actions
  (imu_i2c/D-42).
- The native tests install the models on the fake bus master through
  [`fake_imu_bus`](../../test/native/tests/fake_imu_bus.hpp) and
  [`fake_mpu6050`](../../test/native/tests/fake_mpu6050.hpp), and test the
  library itself in
  [`test_i2c_sim.cpp`](../../test/native/tests/test_i2c_sim.cpp).
