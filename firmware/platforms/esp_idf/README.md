# ESP-IDF platform

Everything in the firmware that touches ESP-IDF: the backends of the shared
components, the peripheral HALs and the UART link transport. The shared code
in [`firmware/components/`](../../components/) reaches the hardware and the
OS only through what is implemented here. The rules are in
[firmware/CLAUDE.md](../../CLAUDE.md) and the
[component rules](../../components/CLAUDE.md).

## Layout

ESP-IDF components, listed in the target's `EXTRA_COMPONENT_DIRS`:

| Component | Owns | Used by |
|---|---|---|
| [uart_comm](uart_comm/README.md) | UART byte transport of the host link | S3 main |
| [bus_master_idf](bus_master_idf/README.md) | I2C and SPI masters, line clear, `Boot0` | S3 main |
| [module_adapters_idf](module_adapters_idf/README.md) | Module hardware seams over the HALs | S3 main, S3 aux |
| [module_seams](module_seams/README.md) | The seams' headers, without the modules | S3 main, S3 aux |
| [motor_hal](motor_hal/README.md) | MCPWM motor outputs | S3 main, S3 aux |
| [rotary_encoder_hal](rotary_encoder_hal/README.md) | PCNT quadrature counters | S3 main, S3 aux |
| [servo_hal](servo_hal/README.md) | LEDC servo outputs | S3 main, S3 aux |

Backend folders, with no `CMakeLists.txt` of their own
(handbook/D-46). The shared component of the same name compiles them under
ESP-IDF, so a new source goes into that component's `CMakeLists.txt`:

| Folder | Compiled by | Implements |
|---|---|---|
| [`core/`](#core) | [core](../../components/core/README.md) | `CoreConfig` from Kconfig and the CoreLink hooks |
| [`core_os/`](#core_os) | [core_os](../../components/core_os/README.md) | Storage, boot state, timers, watchdog, memory, OTA, crash capture |
| [`diag/`](#diag) | [diag](../../components/diag/README.md) | The reporter's hooks and the `esp_err_t` categories |
| [`os_base/`](#os_base) | [os_base](../../components/os_base/README.md) | The clock and `TaskTimer` |
| [`rtos_util/`](#rtos_util) | [rtos_util](../../components/rtos_util/README.md) | Task creation, the HALs' pool mutex |

The shared FreeRTOS code these build on is in each component's
`backend/freertos/`; the STM32 counterpart of this layer is
[platforms/stm32](../stm32/README.md).

## core

- [`core_config_idf.cpp`](core/src/core_config_idf.cpp):
  `coreConfigFromKconfig()` sets the board (`kBoardEsp32s3Devkit`, the only
  S3 main board) with the system type carrying its link defaults, the group
  and capture capacities that fit `CONFIG_UART_COMM_MAX_PAYLOAD`, and what
  the platform allocates after Core for the RAM estimate: CoreLink, the diag
  reporter, 4096 bytes of task control blocks and driver state, and the
  internal capture ring when there is no PSRAM. A new allocation after Core
  is added here.
- [`core_link_platform_config.hpp`](core/include/core_link_platform_config.hpp):
  CoreLink's queue, stack and priority from core's
  [Kconfig](../../components/core/Kconfig), and `kBenchCrash` from
  `CONFIG_CORE_BENCH_CRASH`.
- [`core_link_platform_idf.cpp`](core/src/core_link_platform_idf.cpp): the
  bench crash, the reboot into the ROM download mode
  (`RTC_CNTL_FORCE_DOWNLOAD_BOOT`), and the CPU load from the two idle
  tasks' run-time counters. Only the `core_cfg` task samples it; a build
  without the counters reports 255 for both cores.

## core_os

The adapter contracts are in the
[core_os README](../../components/core_os/README.md); this is what the
ESP-IDF side adds.

- **Storage and boot state**
  ([`kv_store_idf.cpp`](core_os/src/kv_store_idf.cpp)): NVS on the default
  partition; `kvInit()`; the crash count in RTC no-init memory, which
  survives every reset but a power-on; the reset reasons that count as a
  crash (panic, interrupt and task watchdog); `OneShotTimer`.
- **Periodic work** ([`periodic_task_idf.cpp`](core_os/src/periodic_task_idf.cpp),
  [`periodic_timer_idf.cpp`](core_os/src/periodic_timer_idf.cpp)): the build
  fails unless the Task WDT is enabled, initialized and set to panic.
  `start()` waits up to 1 s for the task to register with the watchdog
  before starting its timer; a failure leaves no task behind.
  `PeriodicTimer::stop()` returns only after a fence timer shows that no
  callback still runs.
- **Memory** ([`core_os_idf.cpp`](core_os/src/core_os_idf.cpp)): the capture
  ring in PSRAM, or in internal RAM without it; `freeInternalBytes()`;
  `psramMode()`.
- **OTA** ([`ota_idf.cpp`](core_os/src/ota_idf.cpp)): the app-update API. The
  build fails without `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. `finish()`
  only prepares the image, and `abort()` never rewrites the boot metadata,
  so a power loss can't turn the confirmed image into a new one. An image
  state that can't be read counts as unconfirmed.
- **Crash capture**
  ([`system_diagnostics_idf.cpp`](core_os/src/system_diagnostics_idf.cpp)):
  a wrapper around `esp_panic_handler` (the target links with
  `--wrap=esp_panic_handler`) keeps the PC, cause, address, CPU, task name
  and running ELF hash in RTC memory with a checksum, from IRAM and without
  calling into flash. `initializeCrashCapture()` consumes the record at the
  start of `app_main`; a record with a bad checksum is dropped.
- **Task statistics** (same file): `cacheFixedTaskHandles()` runs once, after
  every fixed task has started, so `GetTaskStats` never walks the kernel's
  task lists. A new or renamed fixed task joins `kFixedTasks`, by its
  FreeRTOS name. The S3 doesn't report heap statistics
  (multi_controller/D-123).
- **Identity** ([`device_identity.cpp`](core_os/src/device_identity.cpp)): the
  factory MAC, and the version, image name and build ID from the running
  image's app descriptor.
- **Error categories**:
  [`errorCategory()`](core_os/include/core_os/error_category.hpp) maps an
  `esp_err_t` to the wire's error category, for OTA and for the diag
  reporter; an error it doesn't name is `Fail`.

## diag

[`diag_platform_idf.cpp`](diag/src/diag_platform_idf.cpp) gives the shared
reporter its clock, reset reason and firmware version, and
[`diag_platform_config.hpp`](diag/include/diag_platform_config.hpp) its queue
depths, stack and priority from diag's
[Kconfig](../../components/diag/Kconfig).
Its error categories come from core_os's `errorCategory()`.

## os_base

- [`clock.cpp`](os_base/src/clock.cpp): `core_os::nowUs()` from `esp_timer`.
- [`task_timer.hpp`](os_base/include/task_timer.hpp): `TaskTimer` over
  `esp_timer`. Its contract is in the
  [os_base README](../../components/os_base/README.md#tasktimer-task_timerhpp).

## rtos_util

- [`task_platform.cpp`](rtos_util/src/task_platform.cpp): pinned task
  creation (core -1 is no affinity) and the free stack in bytes.
- [`pool_mutex.hpp`](rtos_util/include/pool_mutex.hpp): `poolMutex<Pool>()`,
  one mutex for each HAL's peripheral pool.

## Constraints

- ESP-IDF headers, `CONFIG_*` and `sdkconfig.h` stay in this layer and the
  target. The shared code gets their values through `CoreConfig` and the
  platform config headers.
- Backends and HALs return errors; the calling component reports them. The
  exception is an OTA abort that fails in a destructor, which reports
  `core.OtaFailed` itself.
- No native test compiles this layer. The `fw-s3` checks build it, and the
  [bench checks](../../../docs/bench.md) run it.
