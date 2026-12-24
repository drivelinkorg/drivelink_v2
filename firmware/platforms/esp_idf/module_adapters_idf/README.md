# ESP-IDF module adapters

The ESP-IDF backends of the shared module hardware interfaces, over the
low-level [motor](../motor_hal/README.md),
[encoder](../rotary_encoder_hal/README.md) and [servo](../servo_hal/README.md)
HALs. The main S3 firmware and the S3 aux controller
([aux_controller/runtime](../../../../aux_controller/runtime/README.md)'s
`SeamHal`) link them. They build against the seam headers alone
([module_seams](../module_seams/README.md)), not the modules, which need
DriveLink's core.

| File | Implements |
|---|---|
| `motor_hw_idf.cpp` | The motor outputs and quadrature counters |
| `servo_hw_idf.cpp` | The servo outputs |
| `reset_line_idf.cpp` | The optional open-drain auxiliary reset line |
| `pin_drive_idf.cpp` | [`pin_drive::set()`](../../../components/pin_drive/README.md), over `gpio_set_drive_capability()` |

- The modules own their lifecycle and safety rules.
- Each motor, encoder and servo open passes the unit the layout names (and a
  servo's LEDC timer) to the HAL, whose pool keeps it as an owned slot
  (multi_controller/D-87); a pool never picks a unit.
- Each of these opens goes through `core_os::openOrNull()`
  ([hardware_open.hpp](../../../components/core_os/include/core_os/hardware_open.hpp)).
- [`mod_imu_i2c`](../../../components/mod_imu_i2c/README.md) has no adapter
  here: it uses the `bus.i2c` instance, which owns the
  [I2C master](../bus_master_idf/README.md).
