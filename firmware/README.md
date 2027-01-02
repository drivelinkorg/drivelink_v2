# DriveLink firmware

DriveLink builds main-controller firmware targets under `targets/`:

- [`targets/esp32s3/`](targets/esp32s3/README.md): ESP-IDF project ([startup rules](targets/esp32s3/main/CLAUDE.md)) built on the platform code in [`platforms/esp_idf/`](platforms/esp_idf/README.md).
- [`targets/stm32h723/`](targets/stm32h723/README.md): bare-metal CMake target (sector-0 loader and FreeRTOS app) built on the platform code in [`platforms/stm32/`](platforms/stm32/README.md).

Adding a target is documented in [docs/adding-a-target.md](../docs/adding-a-target.md).

## Components

Shared by the main targets, and most of them by the
[virtual device](../host/vdev/README.md) and the native tests:

| Component | Owns |
|---|---|
| [core](components/core/README.md) | Module lifecycle, loop execution, device configuration, safety and device services. |
| [core_os](components/core_os/README.md) | Platform interfaces: periodic work, storage, boot state, memory, OTA, and their native backends. |
| [os_base](components/os_base/README.md) | The clock, mutex, event, `TaskTimer` and real-time guard, which every image can link. |
| [link](components/link/README.md) | RX dispatch, command buffers and TX stream slots. Shared codecs and frame scanning live in [protocol](../protocol/README.md). |
| [diag](components/diag/README.md) | Diagnostic records, counters and reporting to the host. |
| [pin_drive](components/pin_drive/README.md) | The call that sets an output pin's drive, implemented per platform. |
| [rtos_util](components/rtos_util/README.md) | FreeRTOS tasks, queues and delay helpers. |
| [bus_master](components/bus_master/README.md) | Separate I2C and SPI master interfaces for shared firmware. |
| [module_catalog](components/module_catalog/README.md) | The module types both main targets register. |
| [mod_bus](components/mod_bus/README.md) | Auxiliary bus timing, node attachment and I2C recovery policy. |
| [mod_aux_link](components/mod_aux_link/README.md) | The link to an aux controller (`link.aux`) and the module types on its channels. |
| [mod_motor](components/mod_motor/README.md) | Motor actuator, encoder feedback and cascade controller module types. |
| [mod_servo](components/mod_servo/README.md) | Positional RC PWM servo actuator module type (`actuator.servo_pwm`). |
| [pid](components/pid/README.md) | Header-only PID kernel used by the controller. |
| [cascade](components/cascade/README.md) | Cascade control logic of `controller.cascade_pid`, shared with the aux controller. |
| [velocity_estimator](components/velocity_estimator/README.md) | Encoder velocity estimator, shared with the aux controller. |
| [imu_fusion](components/imu_fusion/README.md) | Orientation from a gyro and an accelerometer (x-io Fusion), for sensors without on-chip fusion. |
| [mod_imu_i2c](components/mod_imu_i2c/README.md) | I2C IMU (`imu.i2c`) with one driver per sensor model: BNO055 and MPU6050. |
| [mod_mock](components/mod_mock/README.md) | Mock module types shared with the virtual device. |
| [i2c_sim](components/i2c_sim/README.md) | Simulated I2C sensors for the virtual device and the native tests; no target links it. |
| [fw_update](components/fw_update/README.md) | The pure update engine of the STM32 loaders. |

The ESP32-S3's HALs, bus masters, UART transport and backends are listed in the
[ESP-IDF platform README](platforms/esp_idf/README.md#layout), the STM32's in the
[STM32 platform README](platforms/stm32/README.md#layout).

## Layers

Every firmware folder has a layer, and a component includes and links lower layers
only. The `layers` check ([tools/layers.py](../tools/layers.py)) compares the
includes and CMake files with one table, [tools/layers.yaml](../tools/layers.yaml):

| Layer | Holds |
|---|---|
| 7 | Every target, main and aux; the aux runtime with its adapters |
| 6 | `platforms/esp_idf/*` and `platforms/stm32/*` |
| 5 | `mod_*` and `module_catalog` |
| 4 | `core` |
| 3 | `link`, `diag`, `pin_drive`, `bus_master`, `i2c_sim` |
| 2 | `rtos_util`, then `os_base`, then `core_os` |
| 1 | `protocol`, `hwcaps`, `pid`, `cascade`, `velocity_estimator`, `imu_fusion`, `fw_update`, the aux `common` and `bootloader` |

```bash
python tools/layers.py            # every finding, with its file and line
python tools/layers.py --pairs    # the dependencies inside one layer
```

- **A row for every folder** (static_analysis/D-11): a layer, the component it is
  a backend of, or the reason why it is not a component. A platform backend uses
  that platform's drivers from layer 6 but counts with its component in the
  search for cycles (static_analysis/D-37), and it uses no component above its own
  (static_analysis/D-40).
- **Inside one layer** a dependency needs an entry under `exceptions` with its
  headers and a reason (static_analysis/D-12). An unused entry or header fails.
- **Never allowed,** also not by an entry: a dependency on a higher layer, a cycle
  (static_analysis/D-13), and one between two platforms, two targets or two
  adapters of the aux runtime (static_analysis/D-14).
- **SDK headers:** layers 1 to 5 and the shared part of the aux runtime include no
  ESP-IDF, HAL or CMSIS header. FreeRTOS headers are allowed in a component's
  `backend/freertos/` and in the aux runtime.
- **A header that a platform or a target supplies** (`task_timer.hpp`,
  `diag_platform_config.hpp`) is listed with its owner and its providers.
  Including it is a dependency on the owner only.
- **CMake counts too:** `REQUIRES`, `target_link_libraries` and a path into
  another component. A command, property or variable that the tool doesn't know is a
  finding. Write it another way, or teach the tool; the `cmake` part of the table
  explains the names it can't work out.
- **Nothing unused in the table:** an unknown key, or a header pattern or CMake name
  that no file needs, is a finding.
- **Banned calls** (static_analysis/D-38): bare FreeRTOS task create and delete,
  `ESP_ERROR_CHECK`, `ESP_LOG*` and `LINK_LOG*`, `is_always_lock_free` and
  `pdMS_TO_TICKS`. Each finding names the replacement.

Not checked: tests (a component's own `test/` folder and the two test trees), the vdev and
`fixture/`.

When a finding needs a dependency upwards, move the shared part down or let the
lower component call an interface that the upper one implements, as `core_os` does
with its [diagnostic sink](components/diag/README.md#the-core_os-sink).

## Configuration

| Change | Source of truth |
|---|---|
| UART port, queue depths or task stacks on the ESP32-S3 | The owning component's Kconfig, for example [uart_comm/Kconfig](platforms/esp_idf/uart_comm/Kconfig). |
| The same on the STM32H723 | The headers in [targets/stm32h723/config](targets/stm32h723/config). |
| Wire message or stream channel ID | [Protocol registry](../protocol/defs/registry.yaml). |
| Serial link rate and pins, capacity limits, diagnostic timing, device loop rates, persistent module parameters or layout | Device configuration, edited over the host link and saved on the device (NVS on the ESP32-S3, external flash on the STM32H723). See the [core configuration contract](../docs/protocol/core.md). |

## Build, test and release

Use the [development commands](../docs/development.md#commands) for source builds, the [validation matrix](../docs/development.md#validation-toolsvalidatepy) for automated checks, and the [firmware test rules](test/CLAUDE.md) and [bench procedure](../docs/bench.md) for physical checks.

A release has one firmware package per ESP32-S3 image (`esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip`); each package’s `README.txt` names the boards its image is for and gives its flashing instructions. The [firmware packager](../tools/package_fw.py) generates the commands for the image layout and identifies which flashing methods preserve NVS. The [other controllers](../docs/development.md#firmware-packages) have packages too, which no release holds yet. See the [version convention](../docs/development.md#version-version) for the embedded app version.

Regenerate firmware notices from the repository root:

```bash
python host/gui/notices/gen_notices.py --write --manifest firmware/targets/esp32s3/notices/notices.json --output firmware/targets/esp32s3/notices/THIRD_PARTY_NOTICES.txt
python host/gui/notices/gen_notices.py --write --manifest firmware/targets/stm32h723/notices/notices.json --output firmware/targets/stm32h723/notices/THIRD_PARTY_NOTICES.txt
```
