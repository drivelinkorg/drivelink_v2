# ESP32-S3 firmware images — Status

[Design](design.md) · [Roadmap](roadmap.md). Every phase is a PR into the
`esp32s3_images` integration branch from `esp32s3_images-phase-<id>`,
branched from `esp32s3_images`. The branch was cut from `main` at `e7f995e`
on 2026-12-14, carries the plans (V0) as its first commits, takes `main`
through sync PRs, and is promoted into `main` once (V10). Phases V1 to V8
are verified in the cloud only; every hardware check waits for V9.

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase, each with its own ratings.

Ratings (1–10) are planning estimates, to choose the agent and model for a
phase. The phase's planning stage re-rates it.
- **Difficulty (D):** how hard it is to get right: reasoning depth, how
  subtle the failure modes are (boot, flash layout, the wire), and whether
  bugs only show on hardware.
- **Importance (I):** what rides on it: how many later phases build on it,
  and the cost of a mistake that ships (a board that won't boot or update,
  the wire, a wrong pin).

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| V0 | Plans: design, roadmap, status | | 2 | 6 | in review | on the branch |
| V1 | Configuration fragments and the 4 MB layout | V0 | 4 | 8 | merged | [#270](https://github.com/drivelinkorg/drivelink_v2/pull/270) |
| V2 | bench_fw.py `--image` | V1 | 3 | 6 | merged | [#274](https://github.com/drivelinkorg/drivelink_v2/pull/274) |
| V3 | Packaging and image names | V1 | 3 | 7 | merged | [#275](https://github.com/drivelinkorg/drivelink_v2/pull/275) |
| V4 | CI matrix and size check | V3 | 3 | 6 | merged | [#281](https://github.com/drivelinkorg/drivelink_v2/pull/281) |
| V5 | Pin groups in hwcaps and at boot | V0 | 6 | 8 | merged | [#271](https://github.com/drivelinkorg/drivelink_v2/pull/271) |
| V6 | Core v14: image name and closed groups | V1, V5 | 7 | 9 | merged | [#280](https://github.com/drivelinkorg/drivelink_v2/pull/280) |
| V7 | HIL runner support | V2 | 4 | 6 | merged | [#279](https://github.com/drivelinkorg/drivelink_v2/pull/279) |
| V8 | Guide | V3, V5 | 2 | 5 | merged | [#282](https://github.com/drivelinkorg/drivelink_v2/pull/282) |
| V9 | Hardware and HIL (last) | V1–V8 | 6 | 9 | merged | [#291](https://github.com/drivelinkorg/drivelink_v2/pull/291) |
| V10 | Promote `esp32s3_images` → `main` | V9 | 3 | 8 | in review | promote PR into `main` |

Why the highest ratings:
- **V6 (7, 9):** a wire bump across firmware, host, GUI, vdev and the
  agent, plus an app descriptor format change that OTA relies on.
- **V9 (I 9):** the first time any of this runs on a board: boot of each
  image, OTA from the old 16 MB table, and the nightly on two images.
- **V1, V5 (I 8):** V1 changes the flash layout every later phase builds on;
  V5 changes which pins a layout may use.

## Decisions

Decided with the user in chat on 2026-12-14; the full list is in
[design §2](design.md#2-decisions-in-brief). The most consequential:

- **Three images** (generic, r8-xip, r2-xip), XiP recommended for boards
  with PSRAM, picked manually; octal flash deferred.
- **A 4 MB partition table** for every image.
- **Runtime pin groups** (option B) reported in GET_INFO, in one core v14
  bump with the image name.
- **Armed rules unchanged** in every image.
- **The XiP images ship on the current HIL tests**; nightly covers r8-xip
  and generic; a release needs both green.
- **One integration branch**, promoted to `main` once; hardware tests last.

Confirmed with the user on 2026-12-14 after the roadmap was written:

- **App descriptor:** its format is bumped to carry the image name; the H723
  writes its own name (V6).
- **Aux boards:** the aux S3 board files keep GPIO26 and 33–37 reserved (V5).
- **Bench default:** `bench_fw.py` builds r8-xip by default from V2, before
  V9 tests it on hardware.
- **Generic's nightly:** the normal-image cases only, without rebuilt
  `bench` and `hil-app` images (V7, V9).
- **Branch:** the plans branch `esp32s3_images` is the integration branch.
- **V5** (pin groups) depends only on V0 and may run alongside V1.

## Open points

- **OTA from 16 MB boards** (design §5): checked in V9.
- **An R2 board** for the bench, to test r2-xip and the no-PSRAM fallback.
- **PSRAM that didn't come up** (V5): the generic image (octal,
  ignore-not-found) closes `psram` when it finds none, because a quad chip's
  select may still be on GPIO26; an R0 board loses GPIO26 under it. V9's R2
  board checks the quad case ([phase-V5.md](phase-V5.md)).

## Handoffs

One short note per finished phase or sub-phase: what later phases can now
use (with links to the READMEs), known limits, and deviations from the
design.

**V0 (plans).** The design, the roadmap and this status file, on
`esp32s3_images`. Nothing to build on yet.

**V1 (fragments and the 4 MB layout, [phase-V1.md](phase-V1.md)).** Every
S3 image is `sdkconfig.defaults` plus at most one fragment:
`sdkconfig.r8-xip` (was `sdkconfig.xip`) or `sdkconfig.r2-xip`
(self-contained, quad mode). `partitions.csv` is the 4 MB table with two
0x1F0000 slots, and every S3 build, the HIL app included, has the 4 MB
setting. What later phases can use:
- `tools/s3_images.py`: the image names, `defaults(image)` for
  `SDKCONFIG_DEFAULTS`, and `check`, which verifies a build's `sdkconfig.h`
  against its image. V2's `check_config()` and V3's packaging can read it
  instead of repeating the table.
- Checks `fw-s3-r8-xip` and `fw-s3-r2-xip` (CI `firmware` job) build the XiP
  images in `build_<image>/`; `fw-s3` and `fw-s3-package` check the generic
  image's settings. If V3 makes `fw-s3-package` build all three, these two
  checks can go.
- `bench_fw.py xip` builds r8-xip until V2 replaces it with `--image`.
- `check` also pins `SPI_FLASH_SIZE_OVERRIDE` off (so a 4 MB app behind the
  old 16 MB bootloader can still reach 0x420000) and `SPIRAM_USE_MALLOC` off.
  The XiP checks delete `build_<image>/sdkconfig` before each build.
- A local `sdkconfig` from before V1 keeps the 16 MB setting, and the checks
  and `bench_fw.py` then refuse it: delete `firmware/targets/esp32s3/sdkconfig`,
  `build_*/sdkconfig` and `firmware/test/uart_comm/sdkconfig` first.
- The CI `firmware` job runs all three cells when any one is selected, so the
  HIL app now builds on every S3 app change. V4 reshapes the matrix.

Known limits: `protocol::kOtaSlotBytes` is still 0x400000 (native OTA and the
CLI's raw limits only; left for V6). `tools/guide.py`'s 16 MB fallback was
resolved in V8. The bench S3 stays on the F9 16 MB table
until a USB flash of `normal` from this branch, so the HIL runner's
partition check refuses it until then. Deferred to V9, in the
[hardware checklist](../hardware-checklist.md#esp32-s3-images-v1-fragments-and-the-4-mb-layout):
each image's boot, r2-xip failing clearly on octal PSRAM, and OTA from a
16 MB-table board.

**V2 (bench_fw.py `--image`, [phase-V2.md](phase-V2.md)).** `bench`,
`normal`, `debug` and `ota-image` take `--image generic|r8-xip|r2-xip`,
default `r8-xip`; the `xip` mode is gone. What later phases can use:
- `bench_fw.build_dir(mode, image)`, `idf_options(mode, image)`,
  `partition_table(image)` and `check_config(mode, image)`; the generic image
  keeps each mode's old directory, an XiP image adds its name
  (`build_r8-xip`, `build_bench_r8-xip`, ...).
- `build_app(mode, logfile, image=DEFAULT_IMAGE)`: V7 passes the runner's
  image. Until then the HIL runner builds r8-xip and takes its partition
  table from `partition_table()`. During a pending recovery `normal` may
  flash only `RESTORE_IMAGES` (the default and generic).

Known limits: a plain `bench_fw.py normal` and the VS Code flash tasks now
flash r8-xip; `--image generic` gives the old build. Deferred to V9, in the
[hardware checklist](../hardware-checklist.md#esp32-s3-images-v2-bench_fwpy---image):
r8-xip bench, debug and OTA candidate builds on the bench, and the HIL runner
on r8-xip.

**V5 (pin groups).** The S3 devkit's GPIO33–37 are group `octal` and
GPIO26 group `psram` ([hwcaps README](../../hwcaps/README.md), pin groups).
`core_os::psramMode()` reports the PSRAM that came up; boot turns it into
`CoreConfig::closed_pin_groups` (`core::closedPinGroups()`), which layout
validation and the link checks use. Every other caller, the host included,
keeps both groups closed (`pin_group::kAll`), and vdev reports octal PSRAM so its groups stay closed too. For V6: the byte GET_INFO
carries is `CoreConfig::closed_pin_groups`, already in the GET_INFO bit
order; the host applies it with the `closed_groups` arguments of `pinFlags`,
`isModulePinAllowed` and `CheckOptions`. `hwcaps_hash` is unchanged
(computed with every group closed). Deviations: PSRAM looked for and not
found closes `psram` (stricter than design §7), and the phase plan was
written without a planning round with the user ([phase-V5.md](phase-V5.md)).

**V7 (HIL runner on both images, [phase-V7.md](phase-V7.md)).**
`tools/hil.py` builds `normal` and `bench` on r8-xip and adds the `generic`
runner image (normal firmware on generic). Nightly reruns the normal-image
cases on generic; the paths in `AFFECTED_GENERIC` also run the bare cases
there (`run --generic` by hand). `hil.py release-check [REV]` needs a
passing nightly of the commit on both images. Known limits: the OTA case
runs only from r8-xip; r2-xip has no runner image. Deferred to V9, in the
[hardware checklist](../hardware-checklist.md#esp32-s3-images-v7-hil-runner-on-both-images):
every real run.

**V8 (guide, [phase-V8.md](phase-V8.md)).** A "Choose a firmware image"
page (`guide/src/content/docs/firmware-images.mdx`) maps module markings to
the three images; downloads lists a zip per image and the flash, update and
reference-build pages link to it. `tools/guide.py` `firmware_entries()` names
the zips of the release in `VERSION`: one per image after 0.3.2
(`LAST_SINGLE_IMAGE_RELEASE`), the single 16 MB zip up to it with a note on
the pages and that release's esptool flags, so the first release with the
images needs no guide change. The web flasher must be given the generic
package. For V6: the page's pin section carries an `<Incomplete>` marker
(the app keeps GPIO26–37 on every board); remove it, and say GPIO33–37 are
free without octal PSRAM, once the host applies the closed groups. Nothing
deferred to V9.

**V6 (core v14, [phase-V6.md](phase-V6.md)).** The app descriptor is
format 2 (104 bytes: format 1's fields plus a NUL-padded 16-byte image name,
[ota.md](../../docs/protocol/ota.md#app-descriptor)); each S3 image's name
comes from `CONFIG_DRIVELINK_IMAGE_NAME` in its sdkconfig file, which
`tools/s3_images.py check` verifies and `package_fw.py` checks in the app,
and the H723's is `stm32h723`. GET_INFO (core v14,
[core.md](../../docs/protocol/core.md#system-family-1)) ends with
`image_len u8 | image | closed_groups u8`. What later phases can use:
`DeviceInfo::image` and `closed_groups` in libdrivelink (the CLI prints both
in `info`); online allocation applies the board's closed groups (offline
planning and aux boards keep all closed); `otaImageWarning()`, the CLI's
`image_warning` and the GUI dialog's warning; vdev `--image NAME` and
`--psram none|quad|octal|not-found` (default octal on the S3, none on the
H723). The guide's pin section is complete and the update page says a 0.3.2
board needs one USB flash. Known limits: format 1 and format 2 refuse each
other (the user's choice), so each board moves to V6 by one USB flash; an
image mismatch is a warning, since rollback covers it.
`protocol::kOtaSlotBytes` is now the 4 MB table's 0x1F0000 slot.

**V9 (hardware and HIL).** Ran on the unloaded N16R8 bench S3 (`COM3`) and WeAct MiniSTM32H723 (`COM10`) from synced `esp32s3_images` (`2eb4acf7` merge + post-merge `host-win` / `test_ota.cpp` fixture fix `2aa6a2a3`). Passed: H723 V6 DFU (`bench_fw.py h723 --erase` full loader+app needed on M9a+ boards); S3 `generic` and `r8-xip` boots, `r2-xip` PSRAM boot refusal (`rst:0xc`); V2 `bench`, `debug` + JTAG (`$dbreakc0=$dbreakc1=0`) and `ota-image`; `hil.py run --suite bare` (`20261215-104835-2aa6a2a`, `22 pass, 1 deferred`), `--suite bare --generic` (`20261215-110124-2aa6a2a`, `44 pass, 2 deferred`), `--suite nightly` (`20261215-114548-2aa6a2a`, `72 pass, 18 deferred`, fixture skipped, `hil.py review` exit 0, `release-check` exit 0 at `2aa6a2a3` and exit 1 at `99420b8a`); F7b 1 kHz timings (`r8-xip` 52/59/121/157/89 us vs `generic` 93/107/236/308/421 us, `0` overruns); V5/V6 `GET_INFO` (`closed_groups: 3`), `GPIO33/37/26` refusal (`GpioNotAllowed` detail 24 vs `GPIO4`), and manual V6 GUI verification (`Image`, closed PSRAM pins `GPIO26, GPIO33–37`, `build_r2-xip` OTA warning); OTA matrix (`generic`↔`r8-xip` warnings, 16 MB table `ota_1` at `0x420000` with NVS kept, USB 4 MB restore, forced `r2-xip` warning & rollback); armed `SAVE` & `OTA` refusal on `r8-xip`; and clean restore of both boards. Deferred: `r2-xip` on an R2 board, no-PSRAM fallback (no board), and Pico 2 fixture cases (unplugged during V9).

## Notes for later phases

- **All phases.** Record each hardware check you defer in the
  [hardware checklist](../hardware-checklist.md), naming V9, and list it
  under V9 below.
- **All phases.** `main` keeps moving with other lines (multi-controller,
  HIL, aux). Sync before each phase, and expect conflicts in
  `tools/validate.py`, `docs/development.md`, `docs/bench.md` and
  `tools/hil.py`.
- **V9.** Deferred hardware checks, added by each phase as it closes:
  - V5: [both pin groups close at boot on the N16R8 bench board and a
    layout on GPIO33–37 or GPIO26 is refused](../hardware-checklist.md#esp32-s3-images-pin-groups-v5).
  - V6: [one USB flash per board to move to V6; GET_INFO shows the image and
    both groups closed on the bench; the CLI warns when an r2-xip file is
    offered to the r8-xip board; the GUI's image and PSRAM pins](../hardware-checklist.md#esp32-s3-images-image-name-and-closed-groups-v6).
  - V7: [nightly on both images, a changed-path run on generic and the
    release check](../hardware-checklist.md#esp32-s3-images-v7-hil-runner-on-both-images).
