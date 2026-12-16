# Phase V1 — Configuration fragments and the 4 MB layout

[Design](design.md) §4–5 · [Roadmap](roadmap.md#v1--configuration-fragments-and-the-4-mb-layout) ·
[Status](status.md)

Branch `esp32s3_images-phase-V1`, cut from `esp32s3_images` at `2b3c3a9`, PR
into `esp32s3_images`. The user asked for the phases to run without a
planning stop, with an independent review of the critical ones; the
choices below were made in the phase and are listed for that review.

## Steps

1. **Fragments.** `sdkconfig.xip` becomes `sdkconfig.r8-xip`
   (`SPIRAM_XIP_FROM_PSRAM` on, `SPIRAM_IGNORE_NOTFOUND` off). New
   `sdkconfig.r2-xip` is self-contained: the same two lines plus
   `SPIRAM_MODE_QUAD`, so every image is `sdkconfig.defaults` plus at most one
   fragment. `sdkconfig.defaults` stays the generic image.
2. **Layout.** `partitions.csv` becomes the 4 MB table of design §5 (two
   0x1F0000 slots at 0x20000 and 0x210000; NVS, otadata and phy_init kept);
   `ESPTOOLPY_FLASHSIZE_4MB`.
3. **HIL app.** `firmware/test/uart_comm/sdkconfig.defaults` follows to
   `ESPTOOLPY_FLASHSIZE_4MB`. The runner writes it into a slot of the
   production table, so its own default table never reaches the board; the
   flash setting now agrees with every other S3 build. Its default
   partition table stays.
4. **bench_fw.py (minimal).** The flash size check is 4 MB and the `xip`
   mode reads `sdkconfig.r8-xip`. Everything else waits for V2.
5. **Image table and settings check.** `tools/s3_images.py` names the images
   and their fragments (one place for V2 and V3 to read) and `check`s a
   build's generated `sdkconfig.h`: the 4 MB setting, XiP with instruction
   fetch and rodata exactly for the XiP images, the PSRAM mode, and PSRAM
   optional only for generic. Without it a zero-warning build would not show
   that a fragment took effect (for example the quad-mode choice in r2-xip).
6. **Cloud builds.** New checks `fw-s3-r8-xip` and `fw-s3-r2-xip` build each
   XiP image in `build_<image>/` and run the settings check; CI runs them as
   two more cells of the `firmware` job. `fw-s3` (generic) and
   `fw-s3-package` gain the same check for the generic image.
7. **Guide tooling.** `tools/guide.py` accepts only a 4 MB package (a package
   built from this tree), so `guide-preview` keeps working. The fallback for
   the published release stays 16 MB, which is what v0.3.x shipped; V8
   revisits it once a 4 MB release is published.
8. **Docs.** `docs/protocol/ota.md` (slot capacity and the partition
   section, with the old-table boards), `docs/development.md` (checks, CI,
   bench modes), `docs/bench.md`, `firmware/CLAUDE.md` (the XiP line;
   `AGENTS.md` is a link to it).

## Tests

- `tools/tests/test_partitions.py`: pins the whole 4 MB table, slot
  alignment, the 4 MB end and the matching flash setting.
- `tools/tests/test_s3_images.py`: the fragments on disk, the base settings,
  the HIL app's flash setting, and the settings check for every image
  against every other image's header.
- `tools/tests/test_bench_fw.py`: the 4 MB setting and the renamed fragment.
- `tools/tests/hil/test_runner.py`: the slot write goes to 0x210000.
- `tools/tests/validate_tests/`: the new checks' selection, CI job and step
  kinds.
- `guide/tests/test_build.py`: a 4 MB package passes, a 16 MB one is refused.

## Cloud checks

`fw-s3-package` (generic), `fw-s3-r8-xip`, `fw-s3-r2-xip`, `fw-s3-hil-app`,
`hil-unit`, `gen`. A change under `.github/` and `tools/validation/` selects
every job on the PR.

## Deferred to V9

In the [hardware checklist](../hardware-checklist.md#esp32-s3-images-v1-fragments-and-the-4-mb-layout):
boot of each image on the bench board, r2-xip failing clearly on octal PSRAM,
and OTA from a board on the 16 MB table (design §5).

## Not changed here

- `protocol::kOtaSlotBytes` stays 0x400000. Only the native OTA backend
  (native tests, vdev) and the CLI's raw `ota-begin`/`ota-write` limits read
  it; the device reports the real slot size from its partition table. It is
  left for V6, which changes the OTA side of `protocol/` anyway.
- The aux S3 target keeps its own 16 MB setting (aux firmware is out of
  scope).
