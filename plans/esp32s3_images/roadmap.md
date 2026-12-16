# ESP32-S3 firmware images — Roadmap

How the [design](design.md) gets built: phases V0 to V10 on the
`esp32s3_images` integration branch, promoted into `main` once at the end
(V10). Progress and handoffs live in [status.md](status.md).

This file gives each phase its **scope**, **files**, **cloud checks**,
**done when** and **depends on**. When a phase starts, its detailed plan is
made with the user and recorded in `phase-<id>.md` in this folder.

**Hardware comes last.** Phases V1 to V8 are verified only by what cloud CI
and a cloud session can run: builds, native and Python unit tests, generator
checks, the guide build and vdev. Every check that needs a board, the bench,
the HIL runner or the RP2350 fixture is recorded as deferred in the
[hardware checklist](../hardware-checklist.md), naming V9, and runs in V9.
A missing board does not block a PR, as the root `CLAUDE.md` allows.
Nothing reaches `main` until V10, so no release carries half of this work.

---

## Branches

- **Integration branch: `esp32s3_images`**, cut from `main` at `e7f995e`.
  It already holds the plans (V0). Every phase is a PR into it, never into
  `main`.
- **Phase branches:** `esp32s3_images-phase-<id>`, cut from the latest
  `esp32s3_images`.
- **Staying current with `main`:** before a phase starts, if `main` has
  moved, merge `origin/main` into `esp32s3_images` in a sync PR
  (`esp32s3_images-sync-<date>`), as `multi_controller-v13` did. A sync PR
  only merges; conflicts are resolved there, not in a phase PR.
- **CI on PRs into the branch:** `ci.yml` and `docs.yml` run on
  `pull_request` with no branch filter, so a PR into `esp32s3_images` gets
  the same path-filtered jobs (`--affected` against the PR's base) as a PR
  into `main`. A push to `esp32s3_images` itself runs no CI (`ci.yml` runs
  pushes only for `main` and tags); `workflow_dispatch` on the branch gives a
  full run when one is wanted. No `ci.yml` change is needed for the branch.
- **Promote (V10):** a last sync PR, then one PR from `esp32s3_images` into
  `main` with the `ci:full` label.

---

## Dependencies

| Phase | Depends on | Can run alongside |
|---|---|---|
| V0 Plans | nothing | |
| V1 Fragments and 4 MB layout | V0 | V5 |
| V2 bench_fw `--image` | V1 | V3, V4, V5, V6 |
| V3 Packaging and image names | V1 | V2, V5 |
| V4 CI matrix and size check | V3 | V2, V5, V6, V7 |
| V5 Pin groups | V0 | V1 to V4 |
| V6 Core v14 | V1, V5 | V2, V4, V7 |
| V7 HIL runner support | V2 | V4, V6, V8 |
| V8 Guide | V3, V5 | V4, V6, V7 |
| V9 Hardware and HIL | V1 to V8 | |
| V10 Promote | V9 | |

Three tracks after V0:

- **Build:** V1 → V2 → V7, and V1 → V3 → V4.
- **Pins and wire:** V5 → V6 (V6 also needs V1 for the image name).
- **Guide:** V8 once V3 and V5 are in.

Phases that run alongside each other still merge one at a time. Expect small
conflicts in `docs/development.md` (V1 to V4) and `docs/bench.md` (V1, V2,
V7); the later PR rebases on the branch. V3 and V4 both change
`tools/package_fw.py`, so they stay in order.

---

## Workflow

1. **Start.** If `main` has moved, sync it into `esp32s3_images` first
   (see Branches). Branch `esp32s3_images-phase-<id>` from the latest
   `esp32s3_images`.
   Read [status.md](status.md) (this phase's notes and the handoffs it
   links), the design sections the phase implements, this phase's scope, and
   every `CLAUDE.md` on the paths it touches. A phase that needs an earlier
   phase's code starts only after that phase is merged; nothing is stacked on
   an open branch.
2. **Plan with the user.** Agree the files, the ordered steps, the tests for
   each step, the cloud checks and the deferred hardware checks. Record them
   in `phase-<id>.md`.
3. **Build.** Tests land with the code they test; pure logic gets native
   tests. Affected READMEs and docs change in the same PR.
4. **Check.** Iterate with `python tools/validate.py --only <check>` and
   `quick` before pushing. CI is the gate. Add each hardware check the phase
   defers to the hardware checklist with its command, equipment and pass
   criteria, naming V9.
5. **Close.** Update [status.md](status.md) with the phase state, a handoff
   note and the deferred checks. Open the PR into `esp32s3_images`, naming
   what ran locally, what is left to CI and what is deferred to V9. Stop for
   the user before the next phase.

Design changes found along the way go into [design.md](design.md) in the
same PR and are noted in status. Ask before changing the wire or a safety
rule, as the root `CLAUDE.md` requires: the v14 additions in design §6–7 are
agreed, and their exact encodings are confirmed with the user at V6's start.

---

## V0 — Plans

- **Scope:** design, roadmap and status, committed straight onto
  `esp32s3_images` as its first commits; they reach `main` with V10.
- **Files:** `plans/esp32s3_images/`.
- **Cloud checks:** none (a `plans/` change reruns nothing).
- **Done when:** the user has reviewed the plans.
- **Depends on:** nothing.

## V1 — Configuration fragments and the 4 MB layout

- **Scope:** design §4 (fragments) and §5 (layout).
  - `sdkconfig.xip` becomes the r8-xip fragment (`SPIRAM_XIP_FROM_PSRAM`,
    `SPIRAM_IGNORE_NOTFOUND` off); a new r2-xip fragment adds
    `SPIRAM_MODE_QUAD`. The base `sdkconfig.defaults` stays the generic image.
  - `partitions.csv` becomes the 4 MB table; `ESPTOOLPY_FLASHSIZE_4MB`.
  - The minimal `tools/bench_fw.py` edit that keeps it working: the flash
    size check goes from 16 MB to 4 MB and the `xip` mode reads the renamed
    fragment. The `--image` rework is V2.
  - Decide in the phase plan whether the HIL app
    (`firmware/test/uart_comm/sdkconfig.defaults`, 16 MB setting, default
    table) follows.
- **Files:** `firmware/targets/esp32s3/sdkconfig.*`, `partitions.csv`,
  `tools/bench_fw.py`, `tools/tests/test_partitions.py`,
  `tools/tests/test_bench_fw.py`, `docs/protocol/ota.md` (partition section),
  `docs/development.md`, `docs/bench.md`, `firmware/CLAUDE.md` and
  `firmware/AGENTS.md` (the "XiP remains off" line).
- **Cloud checks:** `fw-s3` with each fragment set (generic, r8-xip, r2-xip),
  zero warnings; `fw-s3-hil-app`; `hil-unit`; `gen` (tools tests, including
  `test_partitions.py`).
- **Deferred to V9:** boot of each image on the bench board; OTA from a
  board on the 16 MB table (design §5).
- **Done when:** all three configurations build at zero warnings and the
  partition test pins the new table.
- **Depends on:** V0.

## V2 — bench_fw.py `--image`

- **Scope:** design §8. Drop the `xip` mode; `normal`, `bench`, `debug` and
  `ota-image` take `--image generic|r8-xip|r2-xip`, default `r8-xip` from
  this phase on, before V9 tests it on hardware; one
  build directory per image; `check_config()` verifies XiP, instruction
  fetch, rodata relocation and PSRAM mode per image. `tools/hil.py` keeps
  calling it with the default until V7.
- **Files:** `tools/bench_fw.py`, `tools/tests/test_bench_fw.py`,
  `docs/development.md`, `docs/bench.md`.
- **Cloud checks:** `hil-unit` (bench_fw tests, one per image, and the HIL
  runner tests); `bench_fw.py <mode> --image <image> --dry-run` for each
  pair.
- **Deferred to V9:** flashing each image with bench_fw on the bench.
- **Done when:** the dry runs and tests pass for every mode and image.
- **Depends on:** V1.

## V3 — Packaging and image names

- **Scope:** design §4 (zips). `tools/package_fw.py` takes the image and
  writes `drivelink-firmware-<version>-<image>/` and its zip, with the image
  in the README; `fw-s3-package` builds and packages all three images (one
  check or one per image, decided in the phase plan); `tools/release.py`
  and the release assets list the three zips.
- **Files:** `tools/package_fw.py`, `tools/tests/test_package_fw.py`,
  `tools/release.py`, `tools/tests/test_release.py`,
  `tools/validation/` (the `fw-s3-package` check), `docs/development.md`.
- **Cloud checks:** `fw-s3-package`; `gen` (tools tests).
- **Done when:** a package run produces three complete zips with the right
  names, flash settings and `SHA256SUMS`.
- **Depends on:** V1.

## V4 — CI matrix and size check

- **Scope:** design §9. The `firmware-package` job builds and uploads all
  three packages; a size check fails when an app passes about 75 % of the
  0x1F0000 slot (in `package_fw.py`, so local and CI runs agree).
  `CI_JOBS` and `ci.yml` stay in step.
- **Files:** `.github/workflows/ci.yml`, `tools/package_fw.py`,
  `tools/validation/`, `tools/tests/`, `docs/development.md` (CI section).
- **Cloud checks:** a `.github/` change selects every job (`amd64`); the
  size check's unit test, including a failing case.
- **Done when:** CI builds and uploads three packages and the size check
  passes on all of them.
- **Depends on:** V3.

## V5 — Pin groups in hwcaps and at boot

- **Scope:** design §7, without the wire.
  - hwcaps: the S3 board data marks GPIO33–37 group `octal` and GPIO26
    group `psram` instead of `reserved`; the generator and checker take a
    set of closed groups.
  - Firmware: a `core_os` query reports whether PSRAM came up and in which
    mode; core closes the groups at boot and layout validation uses the
    result. Native builds and vdev report "no PSRAM" or a configured value.
  - The host still treats both groups as closed until V6 tells it otherwise,
    so no host-visible behaviour changes here.
- **Files:** `hwcaps/defs/boards/esp32s3_devkit.yaml` (the aux S3 board
  files keep the pins reserved: the aux firmware is out of scope),
  `tools/hwcaps/`, `hwcaps/src/`,
  `hwcaps/include/`, generated outputs, `firmware/components/core_os/`,
  `firmware/platforms/esp_idf/core_os/src/core_os_idf.cpp`,
  `firmware/components/core/`, `hwcaps/README.md`, `firmware/test/native/`.
- **Cloud checks:** `native` (hwcaps tests: groups open and closed; core
  tests: a layout on GPIO33–37 is accepted with `octal` open and refused
  with it closed); `gen` (`hwcaps/gen.py --check`); `fw-s3`; `fw-h723`;
  `aux-native`; `host-linux`.
- **Deferred to V9:** on the bench board (N16R8), both groups close at boot
  and a layout on GPIO33–37 is refused with a clear error.
- **Done when:** the native tests cover both states and every build passes.
- **Depends on:** V0 only; it touches no file V1 to V4 change.

## V6 — Core v14: image name and closed groups

- **Scope:** design §6 and §7 (wire).
  - The app descriptor gains the image name (a descriptor format bump);
    the S3 build stamps it, and the H723 stamp writes its own name.
  - GET_INFO gains the image name and the closed-groups byte at its end;
    core protocol 13 → 14, firmware, host and `docs/protocol/` together.
  - The host applies the closed groups to its board table (planning,
    allocation, GUI pin views) and warns on an OTA image whose name differs
    from the running one.
  - vdev and the agent follow the new GET_INFO.
  - Exact encodings are confirmed with the user at the phase's start. If the
    phase passes about 4000 changed lines, it splits into V6a (wire,
    firmware, vdev) and V6b (host, GUI, OTA warning).
- **Files:** `protocol/include/drivelink/protocol/` (core codec, app
  descriptor), `firmware/components/core/`, `tools/stamp_app_descriptor.py`,
  `tools/stamp_h723_descriptor.py`, `host/libdrivelink/`, `host/cli/`,
  `host/gui/`, `host/vdev/`, the agent, `docs/protocol/core.md`,
  `docs/protocol/ota.md`, generated outputs.
- **Cloud checks:** `gen`, `native`, `fw-s3`, `fw-s3-hil-app`, `fw-h723`,
  `host-linux`, `agent`, `ros`; vdev tests for the new fields, the
  closed-group pin view and the OTA mismatch warning.
- **Deferred to V9:** GET_INFO on the bench board shows the image and both
  groups closed; the CLI warns when an r2-xip OTA file is offered to the
  r8-xip board.
- **Done when:** firmware, vdev and host agree on v14 in tests, and the GUI
  and `config plan` show the vdev board's real pins.
- **Depends on:** V5 (pin groups) and V1 (each image's configuration is
  where its name comes from).

## V7 — HIL runner support

- **Scope:** design §10, code only. `tools/hil.py` gains `generic` as an
  image; `normal` is built as r8-xip; the selection table adds the
  image-specific paths that also run `bare` on generic; nightly runs both
  images (the full suite on r8-xip, the normal-image cases on generic,
  without rebuilt `bench` and `hil-app` images); the release check needs a
  green nightly on both.
- **Files:** `tools/hil.py`, `tools/tests/hil/`, `host/test/hil/`,
  `plans/hil_automation/` notes, `docs/bench.md`.
- **Cloud checks:** `hil-unit` (selection for each new path rule, suite
  plans for nightly on two images, the release check).
- **Deferred to V9:** every real run of the runner.
- **Done when:** the runner's unit tests show the new selection and suite
  plans.
- **Depends on:** V2.

## V8 — Guide

- **Scope:** design §12. A "which image do I pick" page, linked from the
  flash and downloads pages; the downloads page lists the three zips; the
  GPIO33–37 note; r2-xip labelled less tested until it has run on hardware.
  The page says the images are not released yet until the first release
  that ships them.
- **Files:** `guide/src/content/docs/` (new page, `flash.mdx`,
  `downloads.mdx`), the sidebar config, and `tools/guide.py`, whose
  firmware download link still names the single zip from before V3.
- **Cloud checks:** `guide`; `docs.yml` on the PR.
- **Done when:** the guide builds and the page maps every module marking in
  design §12.
- **Depends on:** V3 (zip names) and V5 (the GPIO33–37 behaviour it
  describes).

## V9 — Hardware and HIL (last)

Every check deferred by V1 to V8 runs here, on the bench, from the head of
`esp32s3_images`, in this order:

1. **Each image boots** on the bench board (N16R8): flashed with
   `bench_fw.py normal --image <image>`; r2-xip fails clearly at boot on
   octal PSRAM, as expected.
2. **Bare suites** with the runner on r8-xip, then `bare` on generic.
3. **Nightly:** the full suite on r8-xip and the normal-image cases on
   generic, then `hil.py review`.
4. **Timings:** the F7b measurements (design §3) on r8-xip and generic,
   logged against the F7b numbers.
5. **Pin groups and GET_INFO:** the image name and both groups closed; a
   layout on GPIO33–37 refused with a clear error.
6. **OTA:**
   - generic → r8-xip → generic on the 4 MB table;
   - from a board on the old 16 MB table to a 4 MB-configured app, which
     must still write `ota_1` at 0x420000 (design §5);
   - a USB reflash that moves a board to the 4 MB table;
   - a mismatched image (r2-xip on the R8 board): the host warns, and if
     forced, the boot fails before CONFIRM and rollback restores the old app.
7. **Armed rules** unchanged on r8-xip: SAVE and OTA refused while armed.
8. **Restore** the normal (r8-xip) image, layout and disarmed state; log every
   run in the [hardware log](../hardware-log.md) and retire the checks.

- **Not covered:** r2-xip and the no-PSRAM fallback stay untested on
  hardware until an R2 board (for example an S3 Super Mini) joins the bench;
  they stay in the hardware checklist and the release notes label r2-xip
  less tested.
- **Files:** `plans/hardware-log.md`, `plans/hardware-checklist.md`,
  [status.md](status.md), and fixes for anything the runs find (each fix
  gets its own cloud checks first).
- **Done when:** every step above passes or is a named deferral, and a
  nightly on both images is green.
- **Depends on:** V1 to V8.

## V10 — Promote to `main`

- **Scope:** a last sync PR (`origin/main` into `esp32s3_images`), then one
  PR from `esp32s3_images` into `main`.
- **Cloud checks:** CI with the `ci:full` label, every job green, both
  architectures.
- **Hardware:** if the sync brought firmware, partition, `hwcaps` or HIL
  changes from `main`, repeat the affected V9 runs on the promote head;
  otherwise V9's runs stand. Unrun cases stay in the hardware checklist.
- **Done when:** the promote PR is merged and status says so; the next
  release tag then needs a green nightly on both images.
- **Depends on:** V9.
