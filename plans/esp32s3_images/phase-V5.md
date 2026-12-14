# Phase V5 — Pin groups in hwcaps and at boot

[Roadmap V5](roadmap.md#v5--pin-groups-in-hwcaps-and-at-boot) ·
[Design §7](design.md#7-pins-runtime-groups-option-b) · [Status](status.md)

Design §7 without the wire. The user asked for V5 to be started on
2026-12-14 and does not review phase PRs; this plan was written by the
implementing session from the roadmap's scope, without a planning round with
the user.

## Decisions

- **A closed group is reserved.** A pin of a closed group is treated exactly
  like a `reserved` pin: the checker refuses it as `PinReserved`, which core
  reports as `GpioNotAllowed`. No new conflict kind or detail, so no wire
  change; V6 adds only the GET_INFO byte.
- **Closed by default.** Every API that takes closed groups defaults to
  `pin_group::kAll`. The host, the aux boards, vdev's planning and any core
  that no boot configured keep refusing GPIO26 and 33–37 as before.
- **The hash stays.** `hwcaps_hash` is computed over the board with every
  group closed (a grouped pin hashes as the reserved pin it was), so the S3
  devkit keeps `0xBAD5DBE9`, as design §7 says. The hash therefore does not
  see which group a pin is in; `tools/hwcaps/tests/test_gen.py` pins the
  assignment.
- **PSRAM mode to groups.** `core::closedPinGroups()`: a build without
  PSRAM opens both, quad closes `psram`, octal closes both, an unknown mode
  closes both. PSRAM the build looked for and didn't find (`NotFound`)
  closes `psram`: the generic image (octal, `CONFIG_SPIRAM_IGNORE_NOTFOUND`)
  on a quad module finds nothing, yet GPIO26 is still that chip's select.
  This is stricter than design §7 (which opens both when no PSRAM came up);
  an R0 board loses GPIO26 under the generic image.
- **The link too.** A saved link on a pin of a closed group reads as missing
  (`bootLink`, `linkValid`), like one on any other reserved pin. The S3's
  link pins (43/44) are in no group, so this changes nothing today.
- **Native and vdev.** `core_os::psramMode()` reports None on native unless
  a test calls `native::setPsramMode()`. vdev sets Octal, like the N16R8
  bench board, and has no option for it: until V6 the host can't see the
  device's groups, so an open group in vdev would only make the host and the
  device disagree.
- **The BNO055 bus** re-checks its pins at open with the groups this boot
  closed, the same set core validated the layout with.
- **Kept as the design has it (for V8 and V9).** The opened pins carry no
  `unsafe_at_reset` flag: design §7 has the guide warn that the generic image
  drives GPIO33–37 at boot while it looks for octal PSRAM, rather than refuse
  outputs there.

## Steps and tests

1. **hwcaps types and helpers.** `pin_group` bits (`kOctal` 0x01, `kPsram`
   0x02, GET_INFO's bits), `PinOverlay::group`, `pinGroup()`, a
   `closed_groups` argument on `pinFlags()`, `isModulePinAllowed()`,
   `isLinkPinAllowed()`, `CheckOptions` and `isValidUartLink()`.
   Tests: `hwcaps/test/test_boards.cpp` (each group opens only its pins;
   only the main S3 board has groups), `hwcaps/test/test_checker.cpp`
   (closed groups refuse like reserved; flash pins stay reserved).
2. **Board data and generator.** `group:` in board YAML (validated: known
   group, not with `reserved` or `link_only`), emitted into the C++ overlay
   and the board docs; the S3 devkit's GPIO26 is `psram`, GPIO33–37 `octal`;
   the aux S3 boards are unchanged. Tests: `tools/hwcaps/tests/test_gen.py`
   (the assignment, the bits match `types.hpp`, the hash is unchanged,
   validation errors, the docs).
3. **core_os.** `PsramMode` and `psramMode()` in `memory.hpp`; ESP-IDF from
   `esp_psram_is_initialized()` and `CONFIG_SPIRAM_MODE_OCT`; STM32 None;
   native settable.
4. **core.** `closedPinGroups()`; `BootPlan::closed_pin_groups` set in
   `loadBoot()` and passed to the link; `CoreConfig::closed_pin_groups` from
   `bootConfig()`; `ValidationConfig` and the pending layout use it. Tests:
   `test_core_layout.cpp` (a layout on GPIO33–37 is accepted with `octal`
   open and refused with it closed; GPIO26 with `psram`; the mapping),
   `test_core_boot.cpp` (each PSRAM mode reaches the plan and the config),
   `test_core_link.cpp` (a saved link and a saved layout on the group pins,
   booted on octal PSRAM and without), `test_imu_modules.cpp` (the BNO055
   bus pins).
5. **Docs.** `hwcaps/README.md`, the core and core_os READMEs, the
   generated board page.

## Checks

- Local: `gen`, `native`, `aux-native`, `hil-unit` (the bench inventory reads the board page). `host-linux` needs Qt (left to CI);
  `fw-s3` and `fw-h723` need their toolchains (left to CI).
- Deferred to V9: [ESP32-S3 images: pin groups (V5)](../hardware-checklist.md#esp32-s3-images-pin-groups-v5).
