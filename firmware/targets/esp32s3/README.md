# ESP32-S3 main controller

The ESP-IDF project of the ESP32-S3 main-controller firmware: startup, the
three images' configuration, the partition table and the app descriptor. The
startup rules are in [main/CLAUDE.md](main/CLAUDE.md), the build commands and
traps in the [development guide](../../../docs/development.md), and the bench
in [bench.md](../../../docs/bench.md).

## Images

Each image is `sdkconfig.defaults` plus at most one fragment
([`tools/s3_images.py`](../../../tools/s3_images.py), whose `check` fails a
build whose generated configuration doesn't match its image):

| Image (`CONFIG_DRIVELINK_IMAGE_NAME`) | Fragment | Build directory | PSRAM | Code runs from |
|---|---|---|---|---|
| `esp32s3` (generic) | none | `build/` | Octal, optional: a board without it boots with an internal capture ring | Flash |
| `esp32s3-r8-xip` | [`sdkconfig.r8-xip`](sdkconfig.r8-xip) | `build_r8-xip/` | Octal, required: stops at boot without it | PSRAM (XiP) |
| `esp32s3-r2-xip` | [`sdkconfig.r2-xip`](sdkconfig.r2-xip) | `build_r2-xip/` | Quad, required: stops at boot without it | PSRAM (XiP) |

- With XiP, flash erases and writes (SAVE, OTA) don't stall the code. In the
  generic image they do.
- PSRAM is never part of the general heap (`SPIRAM_USE_MALLOC` is off).
- [`sdkconfig.bench`](sdkconfig.bench) (the crash and stall commands) and
  [`sdkconfig.debug`](sdkconfig.debug) (JTAG) are for
  [`tools/bench_fw.py`](../../../tools/bench_fw.py) only, in their own build
  directories. Never enable `CORE_BENCH_CRASH` in a deployed build.

## Partitions

Every image uses the 4 MB table in [`partitions.csv`](partitions.csv); larger
flash stays unused.

| Partition | Offset | Size |
|---|---|---|
| `nvs` | `0x9000` | `0x6000` |
| `otadata` | `0xF000` | `0x2000` |
| `phy_init` | `0x11000` | `0x1000` |
| `ota_0` | `0x20000` | `0x1F0000` |
| `ota_1` | `0x210000` | `0x1F0000` |

An app image must fit one slot. The update rules are in
[ota.md](../../../docs/protocol/ota.md).

`SPI_FLASH_SIZE_OVERRIDE` stays off: the app keeps the flash size the
bootloader set, so a board that still has the older 16 MB table reaches its
`ota_1` at `0x420000`.

## Source map

| File | Responsibility |
|---|---|
| [`main/main.cpp`](main/main.cpp) | `app_main`: the startup order, the link fallback and the guard that ends an abandoned link trial |
| [`main/app_descriptor.cpp`](main/app_descriptor.cpp) | DriveLink's app descriptor (MCU, board, pin-table hash, image name), placed right after ESP-IDF's in the first segment |
| [`main/Kconfig.projbuild`](main/Kconfig.projbuild) | The bench commands and the image name |
| [`CMakeLists.txt`](CMakeLists.txt) | The component folders and the post-build stamping |
| [`notices/`](notices/) | The third-party notices the release ships ([how to regenerate](../../README.md#build-test-and-release)) |

The module types come from the shared
[module_catalog](../../components/module_catalog/README.md), the rest from the
[components](../../README.md#components) and the
[ESP-IDF platform layer](../../platforms/esp_idf/README.md).

## Constraints

- `COMPONENTS` is `main esp_driver_usb_serial_jtag`: ESP-IDF builds only what
  `main` requires, plus the USB-JTAG driver, which keeps the built-in
  USB-JTAG powered.
- The console and the logs are off in every image. Failures are reported
  through diag.
- Every image is built at `-Os`, set in `sdkconfig.defaults`. On the bench it gave
  the smallest image and the shortest average tick, against ESP-IDF's default
  `-Og` and against `-O2`
  ([issue 427](https://github.com/drivelinkorg/drivelink_v2/issues/427)). Only
  `sdkconfig.debug` uses `-Og`, for stepping. `tools/s3_images.py` refuses a build
  at another level, such as one that kept an older `sdkconfig`, for `bench_fw.py`,
  the HIL runner, the `fw-s3*` checks and the packaging. A plain `idf.py build`
  doesn't check
  ([build traps](../../../docs/development.md#build-traps)).
- An image holds no path of the folder it was built in, so its size doesn't depend on
  that folder ([`DriveLinkSourcePaths.cmake`](../../../cmake/DriveLinkSourcePaths.cmake)).
  The `fw-s3*` and `aux-s3` checks refuse one that does.
- The app version comes from the root `VERSION`; `bench_fw.py`'s
  `-D PROJECT_VER` overrides it.
- [`stamp_app_descriptor.py`](../../../tools/stamp_app_descriptor.py) fills
  the descriptor's version and ELF fields in the `.bin` after each build.
