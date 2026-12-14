# Phase V6 — Core v14: image name and closed groups

[Roadmap V6](roadmap.md#v6--core-v14-image-name-and-closed-groups) ·
[Design §6](design.md#6-image-identity-and-mismatched-ota) ·
[Design §7](design.md#7-pins-runtime-groups-option-b) · [Status](status.md)

The user asked for V6 on 2026-12-14 and does not review phase PRs. The
encodings below were put to the user at the phase's start; the user chose
descriptor format 2.

## Decisions

- **App descriptor format 2** (the user's choice). 104 bytes: format 1's 88
  bytes with `format` = 2, then `image[16]`, the name NUL-padded. No
  fallback for format 1: a device on older firmware refuses a format 2 file,
  and a V6 host refuses a format 1 file, so each board moves to V6 by one
  USB flash ([hardware checklist](../hardware-checklist.md#esp32-s3-images-image-name-and-closed-groups-v6)).
- **Image names.** 1–16 printable ASCII bytes without spaces
  (`protocol::validImageName`): `esp32s3`, `esp32s3-r8-xip`,
  `esp32s3-r2-xip` from `CONFIG_DRIVELINK_IMAGE_NAME` (a Kconfig string each
  sdkconfig file sets; `tools/s3_images.py check` refuses a build whose name
  doesn't match its image), and the fixed `stm32h723`. Both placeholders
  carry the name from the compiler; the stamp scripts keep it and refuse a
  placeholder without a valid name.
- **GET_INFO v14.** `image_len u8 | image | closed_groups u8` after the
  platform identity. The image may be empty (a build without a descriptor,
  such as the native tests); `closed_groups` uses bits 0 `octal` and 1
  `psram` (`protocol::kClosedGroupMask` = `hwcaps::pin_group::kAll`), and a
  host refuses other bits. Core sends `CoreConfig::closed_pin_groups`.
- **Host planning.** `DeviceInfo::closed_groups` defaults to every group
  closed. Allocation with a snapshot uses the snapshot's value for the main
  board; offline planning and aux boards keep every group closed.
- **OTA mismatch is a warning.** `otaImageWarning()` compares the file's
  name with GET_INFO's; the SDK reports it through
  `OtaUpdateOptions::warning` and `OtaUpdateResult::image_warning` and still
  uploads, since an image that doesn't suit the board fails at boot and rolls
  back (design §6). The CLI prints it to stderr and adds `image_warning`; the
  GUI's update dialog shows it. An old device with no image name gives no
  warning.
- **GUI pin views.** The GUI has no board pin picker, so "GUI pin views"
  means: the Device page shows Image and the PSRAM pins it keeps closed, and
  a layout refusal on a closed-group pin says "GPIO N is used by this board's
  PSRAM".
- **vdev.** `--image NAME` (default by MCU) and
  `--psram none|quad|octal|not-found` (default octal on the S3 as in V5, none
  on the H723), so host tests can see each closed-group set.
- **Left from V1.** `protocol::kOtaSlotBytes` becomes the 4 MB table's
  0x1F0000 slot (native OTA and the CLI's raw commands only).

## Steps and tests

1. **Protocol.** Descriptor format 2 and `writeImageNameField`;
   `writeImageIdentity`/`readImageIdentity`; core `kVersion` 14. Tests:
   `protocol/test/test_sha256.cpp` (name parsing and refusals, the GET_INFO
   tail's refusals).
2. **Firmware.** Kconfig `DRIVELINK_IMAGE_NAME`, the S3 and H723
   placeholders, `DeviceInfo::image`, GET_INFO's tail. Tests:
   `firmware/test/native/tests/test_core_commands.cpp` (a quad core reports
   `psram` closed and its name), `test_core_link.cpp`.
3. **Tools.** Both stamp scripts and `s3_images.py`. Tests:
   `tools/tests/test_stamp_app_descriptor.py` (new),
   `test_stamp_h723_descriptor.py`, `test_s3_images.py`.
4. **Host.** libdrivelink `DeviceInfo`, `client.info()`, allocation, OTA
   warning; CLI; GUI; vdev. Tests: `host/test/test_host.cpp` (GET_INFO
   tail refusals), `test_planning.cpp` (GPIO35 and 26 by closed groups),
   `test_ota.cpp` (the warning), `integration.py` (vdev `info` with each
   PSRAM mode), the CLI replay golden.
5. **Scripts and docs.** `uart_comm` protocol version and the S3 smoke's
   GET_INFO parser; `docs/protocol/core.md`, `ota.md`, `agent.md`, the vdev
   README, design §6, the hardware checklist and status.

6. **Guide.** V8's "Choose a firmware image" page loses its `<Incomplete>`
   pin marker: the host now applies the board's closed groups, so GPIO33–37
   are offered on a module without octal PSRAM.

## Cloud checks

`gen`, `native`, `aux-native`, `hil-unit`, `fw-s3`, `fw-s3-r8-xip`,
`fw-s3-r2-xip`, `fw-s3-hil-app`, `fw-h723`, `host-linux`, `agent`, `ros`.

## Deferred to V9

See the [hardware checklist](../hardware-checklist.md#esp32-s3-images-image-name-and-closed-groups-v6):
one USB flash per board to move to V6, GET_INFO on the bench, the CLI's
mismatch warning on a real r2-xip file, and the GUI's Device page.
