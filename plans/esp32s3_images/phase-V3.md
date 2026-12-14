# Phase V3 — Packaging and image names

[Design](design.md) §4 and §9 · [Roadmap](roadmap.md#v3--packaging-and-image-names) ·
[Status](status.md)

Branch `esp32s3_images-phase-V3`, cut from `esp32s3_images` at `d6d78e6`
(V1 merged), PR into `esp32s3_images`. The user asked for the phases to run
without a planning stop, with an independent review of the critical ones; the
choices below were made in the phase and are listed for that review.

## Choices

- **One check for all three packages.** `fw-s3-package` builds and packages
  generic, r8-xip and r2-xip one after another, each in its own build
  directory (`build/`, `build_r8-xip/`, `build_r2-xip/`), so one local run
  and the existing CI `firmware-package` job produce all three zips. It holds
  the locks of all three directories; `fw-s3-r8-xip` and `fw-s3-r2-xip` now
  lock theirs too, so a local run never builds one directory twice at once.
- **Release names.** The package, zip and README use the design's release
  names, `esp32s3`, `esp32s3-r8-xip` and `esp32s3-r2-xip`
  (`drivelink-firmware-<version>-<name>`), kept with the short tool names in
  `tools/s3_images.py` (`NAMES`, `name()`, and `names` on the command line).
  V6 can take the descriptor's image name from there.
- **The packager makes the zip.** `tools/package_fw.py --image <image>`
  writes the folder and `drivelink-firmware-<version>-<name>.zip` beside it
  (the folder's files, no top folder, as the release job zipped them before),
  so local runs and CI publish the same file.
- **The packager checks the build is the image.** It reads the build's
  `config/sdkconfig.h` with `s3_images.problems` and refuses a package whose
  settings are another image's, and it requires the 4 MB flash size in
  `flasher_args.json`. A mislabelled zip would put the wrong image on a board.
- **README and `flash_args.json`.** The README's first line names the image;
  a paragraph (`s3_images.BOARDS`) names the module markings it is for, says
  an XiP image stops at boot without its PSRAM, and labels r2-xip less tested
  (design §10). The OTA paragraph says to update with the same image.
  `flash_args.json` gains `"image": "<name>"`.
- **CI, only as far as three packages need.** `firmware-package` keeps its
  name and check; its timeout goes from 15 to 30 minutes for three builds and
  it uploads each folder and zip in `drivelink-firmware`. `guide-preview` and
  `apt-publish` give the guide's web flasher the generic package. The
  `release` job copies the three zips (names from `s3_images.py names`) after
  checking each package's version and image. The matrix reshaping, the size
  check and any per-image split of `firmware-package` stay in V4.
- **`tools/release.py`** prints the three firmware zips in its release plan
  (`firmware_assets`).

## Tests

- `tools/tests/test_package_fw.py`: the package name per image, the README
  per image, `check_build` for every image against every other image's
  header and a 16 MB flash size, and a full `main()` run on fake builds of
  all three images: three folders and three zips with the right names, the
  full file list, `flash_args.json` (version, image, chip, 4 MB settings),
  `SHA256SUMS` matching every file, and each zip matching its folder. A build
  of another image is refused before anything is written; the default build
  directory follows the image.
- `tools/tests/test_s3_images.py`: the names, `build_dir`, `names` output.
- `tools/tests/test_release.py`: the plan lists the three zips.
- `tools/tests/validate_tests/test_scheduler_modes.py`: the package plan's
  steps per image (fresh sdkconfig, build directory, settings check,
  `--image`) and the locks.

## Cloud checks

`fw-s3-package` (the three builds and packages, zero warnings) in
`firmware-package`; `gen` (tools tests). The `.github/` change selects every
CI job on the PR, `guide-preview` and its generic package included.

## Deferred to V9

Nothing new. Flashing each package on the bench is V9's first step.

## Review

An independent review found no blockers. Fixed in the PR:
- The release job read the image names in a `for` list, where a failing
  `s3_images.py names` would have published no firmware; it now assigns the
  names first (which fails the step) and checks that three zips were copied.
- A failed package run could leave the previous run's zip beside a partial
  folder; the old zip is now deleted with the old folder.
- The plan test pins `reconfigure build` for every image when the version
  differs.
- V8's files in the roadmap now name `tools/guide.py`, whose download link
  still names the single zip.

Left as they are: the 30-minute timeout (the v0.3.2 tag's uncached package
build took 2.5 minutes); a warned local `fw-s3-package` run doesn't wipe its
build directories (as before V3; CI starts clean); the 500 MB ccache now holds
three configurations (V4 can watch the hit rate when it splits the job).

## Handoff

- `tools/s3_images.py`: `NAMES`/`name()` (release names), `BOARDS`,
  `build_dir()`, and `python tools/s3_images.py names`.
- `tools/package_fw.py --image generic|r8-xip|r2-xip [--build DIR]`; the
  default build directory is the image's.
- `fw-s3-r8-xip` and `fw-s3-r2-xip` (CI `firmware` job) now repeat builds that
  `fw-s3-package` also does; V4 can drop them when it reshapes the matrix.
- The `firmware-package` job builds three images in one job (about three
  times the old build time); V4 can split it per image.
- `tools/guide.py`'s download link still names the old single zip
  (`drivelink-firmware-<version>.zip`); the downloads page and that link are
  V8's.
