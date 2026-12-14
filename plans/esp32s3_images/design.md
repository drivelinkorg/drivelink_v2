# ESP32-S3 firmware images — Design

Status: planned with the user on 2026-12-14; nothing is implemented. The
work is built on the `esp32s3_images` branch and promoted into `main` once
([roadmap](roadmap.md)). The
facts below were checked against `main` at `e7f995e`. Decisions are the
user's; where a detail is still open, §13 says so. The wire change in §7 and
the bench change in §10 were agreed in that planning, as the repository rules
ask for a wire change.

---

[Roadmap](roadmap.md) · [Status](status.md)

## 1. Problem and goals

DriveLink is firmware only: it ships no hardware, and users run it on
whatever ESP32-S3 board they have. Today there is one image, built from
`firmware/targets/esp32s3/sdkconfig.defaults`: quad (QIO) flash, a 16 MB
flash setting, octal PSRAM that is optional (`CONFIG_SPIRAM_IGNORE_NOTFOUND`),
and XiP from PSRAM off.

F7b measured XiP from PSRAM as a large win on the loop, but left it as an
isolated evaluation build (`sdkconfig.xip`, `python tools/bench_fw.py xip`)
because turning it on needs a decision about boot and boards without PSRAM.

Goals:

- **Wide compatibility.** One image runs on any quad-flash S3, with or
  without PSRAM.
- **XiP where it helps.** Boards with PSRAM get an XiP image, and that is the
  recommended choice for them.
- **No safety change.** The armed restrictions stay as they are in every
  image.
- **Honest pins.** On a board without octal PSRAM, the pins octal PSRAM would
  use become usable, and the host sees the board's real pins.
- **Same bar as today.** The XiP images ship when they pass the current HIL
  tests.

## 2. Decisions in brief

| Topic | Decision |
|---|---|
| Images | Three: `esp32s3` (generic), `esp32s3-r8-xip` (octal PSRAM, XiP) and `esp32s3-r2-xip` (quad PSRAM, XiP). One release zip each. |
| Octal flash | No image for octal-flash modules (WROOM-2) until someone asks for one |
| Recommended | The XiP images for boards with PSRAM; generic runs on any board |
| Choosing | The user picks the image manually; no auto-detect for now |
| Bar to ship | The XiP images pass the current HIL tests; no extra real-motor gate |
| Armed rules | Unchanged in every image: SAVE, OTA and the other refused-while-armed commands stay refused |
| Partition layout | A 4 MB table for every image (two app slots of 0x1F0000); larger flash stays unused; growth handled when it comes |
| Image identity | The image name goes into the app descriptor (a descriptor format bump; the H723 writes its own name) and GET_INFO, so the CLI and GUI can warn on a mismatched OTA |
| Pins | Runtime pin groups (option B): GPIO33–37 group `octal`, GPIO26 group `psram`; the firmware closes them at boot by what PSRAM it found and reports them in GET_INFO. The aux S3 board files keep these pins reserved (aux firmware is out of scope). |
| Wire | One core protocol bump (v14) carries both GET_INFO additions |
| bench_fw.py | `--image generic\|r8-xip\|r2-xip` replaces the `xip` mode, default `r8-xip` from the start (before the hardware runs test it); CI and bench_fw use the same sdkconfig fragments |
| CI | Builds and packages all three images; a size check fails when an app passes about 75 % of its slot |
| Guide | A "which image do I pick" page mapping module letters to images |
| HIL | `r8-xip` becomes the bench's normal image; `generic` is a fourth image; nightly runs the full suite on r8-xip and the normal-image cases on generic; a release tag needs a green nightly on both |
| Delivery | One integration branch, `esp32s3_images`, promoted to `main` once; hardware tests come last ([roadmap](roadmap.md)) |

## 3. Background: what XiP buys

F7b ([record](https://github.com/drivelinkorg/drivelink_v2/blob/5027f7ab079f423ec29ab62528ca7dd3919473c8/plans/archive/f7b-implementation.md),
2026-11-14) measured a bare S3 with 8 MiB octal PSRAM at 80 MHz, no motor or
IMU, mocks only, 1 kHz loop. Largest `last_run_us`:

| Measurement | XiP off | XiP on |
|---|---:|---:|
| Capture, 1 ref | 75 us | 50 us |
| Capture, 16 refs | 83 us | 53 us |
| Generated step with capture | 222 us | 102 us |
| Linear chirp with capture | 255 us | 125 us |
| Disarmed SAVE during capture | 457 us | 94 us |

XiP copies instructions and rodata into PSRAM: 269,770 + 87,536 bytes, about
349 KiB before mapping alignment. Flash erases and writes (SAVE, OTA) then no
longer stall the code the loop runs. F7b kept the armed SAVE/OTA restrictions
unchanged, and this plan keeps them too.

## 4. Images

| Image | Zip | Flash | PSRAM | XiP | Runs on |
|---|---|---|---|---|---|
| `esp32s3` | `drivelink-firmware-<version>-esp32s3.zip` | quad, 4 MB setting | octal mode, optional | off | any quad-flash S3 |
| `esp32s3-r8-xip` | `drivelink-firmware-<version>-esp32s3-r8-xip.zip` | quad, 4 MB setting | octal, required | on | R8 and R16V modules |
| `esp32s3-r2-xip` | `drivelink-firmware-<version>-esp32s3-r2-xip.zip` | quad, 4 MB setting | quad, required | on | R2 modules |

- **Generic** is today's normal image with the 4 MB layout. On a board with
  octal PSRAM, capture gets the PSRAM ring. On a board with quad PSRAM or none,
  octal PSRAM init fails, `SPIRAM_IGNORE_NOTFOUND` lets it boot, and capture
  falls back to the 32 KB internal ring (`kCaptureFallbackBytes` in
  `firmware/components/core_os/include/core_os/capture_memory.hpp`).
- **r8-xip** sets `SPIRAM_XIP_FROM_PSRAM` and turns `SPIRAM_IGNORE_NOTFOUND`
  off, so a board without octal PSRAM fails clearly at boot instead of running
  without XiP.
- **r2-xip** is r8-xip with `SPIRAM_MODE_QUAD`. See §11 for its trade-off.
- **Octal flash** (WROOM-2, N32R8V and similar) needs an OPI flash image.
  It is left out until someone asks.

`tools/package_fw.py` writes one folder and zip per image, with the image name
in the folder name and README. The package layout inside each zip stays as
today (merged image, parts, `drivelink-app.bin` as the OTA image, ELF,
`flash_args.json`, notices, `SHA256SUMS`).

### Configuration fragments

`sdkconfig.defaults` stays the shared base. Each image adds a fragment, and
the same fragments are used by CI, `tools/package_fw.py` and
`tools/bench_fw.py`:

- generic: the base alone (PSRAM optional, octal mode).
- r8-xip: `SPIRAM_XIP_FROM_PSRAM=y`, `SPIRAM_IGNORE_NOTFOUND` off.
- r2-xip: as r8-xip, plus `SPIRAM_MODE_QUAD=y`.

Today's `sdkconfig.xip` becomes the r8-xip fragment. `sdkconfig.bench` and
`sdkconfig.debug` stay overlays on top of an image.

## 5. Partition layout and flash size

Every image uses a 4 MB table. Today's
`firmware/targets/esp32s3/partitions.csv` has two 4 MiB slots on 16 MB flash.
The new table keeps NVS, otadata and phy_init where they are:

| Name | Offset | Size |
|---|---|---|
| nvs | 0x9000 | 0x6000 |
| otadata | 0xF000 | 0x2000 |
| phy_init | 0x11000 | 0x1000 |
| ota_0 | 0x20000 | 0x1F0000 |
| ota_1 | 0x210000 | 0x1F0000 |

Each slot is about 1.94 MiB. The v0.3.2 app is about 0.48 MiB (measured on
2026-12-14). Flash beyond 4 MB stays unused; growth is handled when it comes,
and the CI size check (§9) gives the warning.

- `sdkconfig.defaults`: `ESPTOOLPY_FLASHSIZE_16MB` becomes
  `ESPTOOLPY_FLASHSIZE_4MB`.
- `tools/bench_fw.py` `check_config()`: the 16 MB check becomes 4 MB.
- `docs/protocol/ota.md` (partition section) and `docs/development.md` (bench
  firmware modes) describe the new table.

**Boards already in the field.** OTA never rewrites the partition table, so a
board on the 16 MB table keeps it through OTA; a USB reflash with the merged
image moves it to the 4 MB table. Implementation must check that a
4 MB-configured app running behind the old bootloader and table can still
read and write `ota_1` at 0x420000 (ESP-IDF can limit flash access to the size
in an image header). An OTA bench run from a 16 MB board covers it.

## 6. Image identity and mismatched OTA

The image name (`esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip`) is written into
the DriveLink app descriptor (`tools/stamp_app_descriptor.py`) and reported in
GET_INFO (§7). The 88-byte format 1 had no room for it, so V6 bumped it to
format 2 (104 bytes, the name NUL-padded in the last 16 bytes; the user's
choice on 2026-12-14, accepting one USB flash per board to move to it); the
H723 stamp (`tools/stamp_h723_descriptor.py`) writes its own image name. The CLI and GUI read the descriptor of an OTA file and warn
when its image differs from the running one.

A wrong XiP image (for example r8-xip on a board without PSRAM) fails at boot,
before the host sends CONFIRM, and rollback restores the old app. The warning
saves the user that round trip; it does not replace rollback.

## 7. Pins: runtime groups (option B)

Today `hwcaps/defs/boards/esp32s3_devkit.yaml` marks GPIO26–37 `reserved`
(SPICS1, the flash pins and the octal PSRAM pins SPIIO4–7 and SPIDQS). On a
board without octal PSRAM, GPIO33–37 are free, and without any PSRAM GPIO26 is
free too.

- **hwcaps.** In the S3 board data, GPIO33–37 become group `octal` and GPIO26
  group `psram`, instead of `reserved`. GPIO27–32 (flash) stay reserved, and
  the aux S3 board files keep all of these pins reserved. The
  generator (`tools/hwcaps/gen.py`) and the checker gain a closed-group set.
- **Firmware.** At boot, the firmware closes `octal` if PSRAM came up in octal
  mode, and `psram` if any PSRAM came up, or if the image looked for PSRAM
  and found none (V5: the generic image's octal probe finds nothing on a
  quad module, whose chip select is still GPIO26). Layout validation uses the result. A
  saved layout that uses a closed pin is refused with a clear error, like any
  other invalid layout.
- **GET_INFO.** One trailing byte with those two bits: bit 0 `octal` closed,
  bit 1 `psram` closed. The host applies it to its copy of the board table, so
  the GUI and `config plan` show the board's real pins. The board id and
  `hwcaps_hash` stay as they are.
- **Wire.** The closed-groups byte and the image name (§6) are added to the
  end of GET_INFO in one core protocol bump to v14. Following the repository
  rule (no wire backward compatibility), firmware, host and `docs/protocol/`
  change together, and hosts check the core version as they do today.

Notes:

- The generic image briefly drives GPIO33–37 at boot while it looks for octal
  PSRAM. Nothing pulse-sensitive, such as a driver enable, should sit on those
  pins. The guide says so.
- A layout that uses GPIO33–37 on a quad board is refused on an R8 board with a
  clear error.
- r8-xip always closes both groups; r2-xip always closes `psram`.

## 8. bench_fw.py

- The `xip` mode goes away.
- `normal`, `bench`, `debug` and `ota-image` gain `--image generic|r8-xip|r2-xip`,
  default `r8-xip` (the bench board is a DevKitC-1 N16R8). The default takes
  effect as soon as bench_fw changes, before the hardware runs test it.
- Each image builds in its own directory from the shared fragments (§4).
- `check_config()` verifies that XiP, instruction fetch and rodata relocation
  are on exactly for the XiP images, that the PSRAM mode matches the image,
  and the 4 MB flash setting.
- Its tests become one per image.
- `docs/development.md` and `docs/bench.md` replace the `xip` mode with
  `--image`.

## 9. CI and packaging

- The `firmware-package` job in `.github/workflows/ci.yml` builds and
  packages all three images (V4 took the XiP images out of the `firmware`
  job, which builds them again for nothing).
- A size check fails when an app passes about 75 % of the 0x1F0000 slot.
- Release assets and the guide's downloads page list the three zips.

## 10. HIL

`tools/hil.py` has three images today (`normal`, `bench`, `hil-app`) and picks
a suite (`bare`, `bare-bench`, `fixture`, `nightly`) from the changed paths.
The 2026-12-14 nightly passed 58 cases.

- **r8-xip** becomes the `normal` image the bench flashes.
- **generic** becomes a fourth image.
- **Nightly** runs the full suite on r8-xip, then the normal-image cases on
  generic. The `bench` and `hil-app` images are not rebuilt on the generic
  base. That adds about half a nightly and a reflash.
- **Changed-path runs** stay on r8-xip, except when a change touches what
  differs between images. These also run the `bare` suite on generic:
  - sdkconfig fragments and partitions;
  - the PSRAM and capture memory code in `core_os`
    (`firmware/platforms/esp_idf/core_os/src/core_os_idf.cpp`);
  - the pin-group logic;
  - `tools/bench_fw.py`.

  This fits the selection table `hil.py` already has.
- **Releases.** A `v*` tag needs a green nightly on both images.
- **r2-xip** stays untested on hardware until an R2 board joins the bench;
  until then its release notes label it less tested.

## 11. The r2-xip trade-off

On quad PSRAM, XiP mainly removes the flash stalls during SAVE and OTA. Quad
PSRAM is slower than octal, so the loop speed-up F7b measured on octal may be
smaller or absent. A 2 MB R2 part leaves capture about 1.6 MB after the
~349 KiB code copy. Its own HIL timings will show whether it beats generic on
those boards.

## 12. Guide

A "which image do I pick" page, linked from the flash and downloads pages:

| Module marking | Image |
|---|---|
| N4, N8, N16, H4 (no PSRAM) | `esp32s3` |
| N4R2, N8R2, N16R2 | `esp32s3-r2-xip` (or `esp32s3`) |
| N4R8, N8R8, N16R8, N16R16VA | `esp32s3-r8-xip` (or `esp32s3`) |

It says the generic image runs on any quad-flash board, that octal-flash
(WROOM-2) modules are not supported yet, and the GPIO33–37 note from §7. The
module list comes from the ESP32-S3-WROOM-1 datasheet.

## 13. Open points

- The OTA check from 16 MB boards in §5.
- An R2 board for the bench (for example an S3 Super Mini) to test r2-xip.
- The octal-flash image, when someone asks.
- Auto-detecting the image, later.
