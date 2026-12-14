# Phase V4 — CI matrix and size check

[Design](design.md) §9 · [Roadmap](roadmap.md#v4--ci-matrix-and-size-check) ·
[Status](status.md)

Branch `esp32s3_images-phase-V4`, cut from `esp32s3_images` at `00c921e`
(V3 merged), PR into `esp32s3_images`. The user asked for the phases to run
without a planning stop, with an independent review of the critical ones; the
choices below were made in the phase and are listed for that review. Per the
user's rule of Dec 14, the PR leaves `status.md` alone; the V4 row is updated
in a `[skip ci]` commit straight to `esp32s3_images` after the merge.

## Choices

- **The size check is in the packager.** `tools/package_fw.py` reads the
  build's own `partition_table/partition-table.bin` (the
  `esp_partition_info_t` entries: magic `AA 50`, type, subtype, offset, size,
  label, flags; it stops at the MD5 entry or blank flash), takes the smallest
  app partition (`0x1F0000` in the 4 MB table) and fails when the app image
  passes 75 % of it (`SLOT_PERCENT`). Reading the built table rather than a
  constant keeps the check right if the table changes; `check_build` already
  pins the 4 MB flash size. Local `fw-s3-package` runs and CI run the same
  code. The packager's first line now prints the app size and its share.
  Today's apps are about 0x81000 bytes, 26 % of the slot (V3's CI log).
- **The XiP checks leave CI.** `fw-s3-r8-xip` and `fw-s3-r2-xip` built the
  same images, with the same zero-warning and settings checks, that
  `fw-s3-package` builds and packages, so the `firmware` job's two XiP cells
  are gone and `CI_JOBS['firmware']` is `fw-s3-hil-app` alone. The checks
  stay in `tools/validate.py` for local iteration, like `fw-s3`. A change to
  the firmware app now runs `firmware-package` and not `firmware`.
- **`firmware-package` stays one job.** V3's run built all three images in
  about 2 min 45 s with the cache warm, and the shared ccache used 22 % of its
  500 MB after the three builds. Splitting it into a matrix would need the
  three uploads merged for `guide-preview`, `apt-publish` and `release`, for
  little gain, so it builds and uploads all three packages as it is.

## Tests

- `tools/tests/test_package_fw.py`: `app_slot` on the 4 MB table (0x1F0000),
  the smallest of two app slots, a table with no app partition and bytes that
  are no table; `check_size` passes at exactly 75 % and fails one byte over
  and at 100 %, with the message naming the share and the limit; a `main()`
  run whose app is past 75 % of a small slot fails before anything is
  written. The fake builds now carry a real 4 MB partition table.
- `tools/tests/validate_tests/test_affected.py`: the `firmware` matrix is the
  HIL app alone, every check but `ros-jazzy`, `fw-s3`, `fw-s3-r8-xip` and
  `fw-s3-r2-xip` runs in CI, and a firmware app change selects
  `firmware-package` but not `firmware`.

## Cloud checks

- A `.github/` change selects every job (`amd64`).
- `Firmware package (ESP32-S3)` prints each image's app share and passes the
  size check on all three.

## Deferred to V9

Nothing new.

## Review

An independent review found no blockers. Fixed:

- Design §9 said the `firmware` job builds the images too; it now says
  `firmware-package` does.
- The size check's failure message read "75.0 % … allows 75 %" one byte
  over; it now gives two decimals and the bytes over the limit.
- An app partition of size 0 raised a traceback; it is now a failure.
- Tests: a table without its MD5 entry, the fake 4 MB table tied to
  `partitions.csv`, and an escaped regex.

Left as they are:

- Required status checks naming the removed cells would block PRs; neither
  `main` nor `esp32s3_images` has branch protection or required checks.
- A warning in the generic build now stops `firmware-package` before the XiP
  images build, where the old cells reported each image on its own. Coverage
  is the same, and a fix shows the next failure.
- A failed size check leaves an earlier run's package of the same version in
  place, as the packager's other pre-checks do.
