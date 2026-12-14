# Phase V8 — Guide

[Design](design.md) §12 · [Roadmap](roadmap.md#v8--guide) · [Status](status.md)

Branch `esp32s3_images-phase-V8`, cut from `esp32s3_images` at `00c921e`
(V1, V2, V3 and V5 merged), PR into `esp32s3_images`. The user asked for the
phases to run without a planning stop; the choices below were made in the
phase and are listed for the review.

## Choices

- **A new page, "Choose a firmware image"** (`firmware-images.mdx`, in the
  "Get DriveLink" sidebar between apt and flashing). It explains the module
  marking (N = flash MB, R = PSRAM MB, V = 1.8 V PSRAM, H4), maps every
  marking in design §12 to an image, says the generic image runs on any
  quad-flash module, that octal-flash (WROOM-2) modules aren't supported, that
  an XiP image stops at boot without its PSRAM, and to update with the same
  image. r2-xip carries a "Less tested" caution. The flash, downloads, update
  and reference-build pages link to it.
- **Pins.** The page says GPIO26 to GPIO32 are kept in every image, GPIO33 to
  GPIO37 too on octal-PSRAM modules, and gives the design §7 warning that the
  generic image drives GPIO33 to GPIO37 briefly at boot. Until V6 the host
  keeps both groups closed, so an `<Incomplete>` marker says the app keeps
  GPIO26 to GPIO37 on every board for now; V6 removes it when the host applies
  the closed groups from GET_INFO.
- **"Not released yet" follows `VERSION`.** The guide's download links name
  the release in `VERSION` (0.3.2 today, with one 16 MB zip). `tools/guide.py`
  `firmware_entries()` gives one zip per image for any release after 0.3.2
  (`LAST_SINGLE_IMAGE_RELEASE`) and the single zip up to it; the esptool
  command takes that release's flags (16 MB up to 0.3.2, the package's or
  the images' 4 MB after). Up to 0.3.2 the image, flash and downloads pages
  show a note that v0.3.2 has a single 16 MB zip instead of the images
  (`FirmwareRelease.astro`, worded about the current release rather than a
  future one, per `guide/CLAUDE.md`); the first release
  that ships the images drops it with no guide change. The minimum flash
  size on the home and flash pages comes from the same data.
- **The web flasher stays the generic image.** `firmware_info()` refuses a
  package whose `flash_args.json` image isn't `esp32s3`, as CI already picks;
  the flasher data names its image (none for a published release from
  before the images). XiP images go through the esptool steps with their zip.
- **Selection.** `tools/guide.py` imports `tools/s3_images.py`, so the
  `guide` check and `docs.yml` now also run for a change there.

## Review

An independent review found no blockers. Fixed: the release note no longer
speaks of a future release; the pin section carries an `<Incomplete>` marker
until V6; the esptool link names the esptool steps; the image page says a
board from before the images runs code from flash like `esp32s3`; the web
flasher shows its image; the non-generic package is refused without
`--release` too; the marking list explains the trailing letter in N16R16VA.
Left: the reference build no longer names 16 MB (the guide describes `main`).

## Tests

`guide/tests/test_build.py`: the page count and slug; the firmware links for
0.3.2 (single zip, 16 MB) and later releases (three zips, generic first,
matching `tools/release.py firmware_assets`); the esptool flags per release,
with and without a package; a non-generic package refused for the flasher;
the flasher's image from a package and from a published manifest before and
after the images. `tools/tests/validate_tests/test_affected.py`: a
`tools/s3_images.py` change selects `guide`.

## Cloud checks

`guide` (unit tests, build, link check); `docs.yml` on the PR; `gen` (tools
tests).

## Deferred to V9

Nothing: the guide runs no firmware.
