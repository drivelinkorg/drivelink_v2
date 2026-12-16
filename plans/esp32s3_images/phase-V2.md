# Phase V2 — bench_fw.py `--image`

[Design](design.md) §8 · [Roadmap](roadmap.md#v2--bench_fwpy---image) ·
[Status](status.md)

Branch `esp32s3_images-phase-V2`, cut from `esp32s3_images` at `d6d78e66`
(V1 merged), PR into `esp32s3_images`. As in V1, the phase ran without a
planning stop; the choices below are listed for the independent review.

## Steps

1. **`--image`.** `bench`, `normal`, `debug` and `ota-image` take
   `--image generic|r8-xip|r2-xip` (names from `tools/s3_images.py`),
   default `r8-xip` (`DEFAULT_IMAGE`). The `xip` mode is gone; `hil-app`,
   `h723` and `fixture` take no `--image`.
2. **One directory per mode and image.** `SDKCONFIG_DEFAULTS` is
   `sdkconfig.defaults`, the image's fragment, then the mode's overlay
   (`sdkconfig.bench` or `sdkconfig.debug`, design §4). The generic image
   keeps each mode's directory (`build` with the repo's `sdkconfig`,
   `build_bench`, `build_debug`, `build_ota`), so a generic flow is
   unchanged; an XiP image adds its name (`build_<image>` for normal, the
   directory `fw-s3-r8-xip`/`fw-s3-r2-xip` use for the same configuration,
   and `build_bench_<image>`, `build_debug_<image>`, `build_ota_<image>`).
   Logs are `build/bench_fw/<mode>-<image>.log`.
3. **`check_config(mode, image)`.** Keeps the mode checks (bench crash,
   debug options, rollback, custom table, USB-JTAG) and checks the image's
   settings with `s3_images.problems`: the 4 MB setting, XiP with
   instruction fetch and rodata exactly for the XiP images, the PSRAM mode,
   PSRAM required for XiP, the flash size override and PSRAM malloc off. A
   failure names the stale-sdkconfig fix.
4. **HIL runner.** `build_app(mode, logfile, image=DEFAULT_IMAGE)`; `tools/hil.py`
   keeps calling it with the default until V7, so the runner now builds
   r8-xip. Its partition table comes from `bench_fw.partition_table()`
   (the normal build of the default image) instead of `build/`, which is no
   longer built by the runner. That one line is the only `tools/hil.py`
   change.
5. **Docs.** `docs/development.md` (modes table and `--image`),
   `docs/bench.md`, `host/README.md` (the OTA paths now default to
   r8-xip), `.gitignore` (`build_bench_*/`, `build_debug_*/`,
   `build_ota_*/`; `build_xip/` dropped).

6. **Recovery.** While a runner recovery record is pending, `normal` may
   flash only the runner's image (the default) or generic
   (`RESTORE_IMAGES`), so a manual restore never flashes r2-xip on the N16R8.

## Tests

- `tools/tests/test_bench_fw.py`: every mode and image's directory and
  defaults, distinct directories, the default image and the missing `xip`
  mode, each image flashing only with its own settings (every image against
  every other), a stale other-image header refused in bench and debug, the
  OTA candidate per image, `build_app` for the HIL runner, and a dry run of
  every mode and image.
- `tools/tests/validate_tests/test_affected.py`: `hil-unit` now reads
  `tools/s3_images.py`.

## Cloud checks

- `hil-unit` (bench_fw tests and the HIL runner tests) and the tool tests.
- `bench_fw.py <mode> --image <image> --dry-run` for every pair (run
  locally; covered by the dry-run test).

Ran locally: `python3 -m unittest discover -s tools/tests`,
`tools/tests/hil`, the pytest HIL harness (`host/test/hil`, same result
as the base) and every dry run. No firmware is built in V2; CI's firmware
jobs build the same configurations through `validate.py`.

## Deferred to V9

Flashing each image with bench_fw on the bench, in the
[hardware checklist](../hardware-checklist.md#esp32-s3-images-v2-bench_fwpy---image):
r8-xip bench and debug firmware, an r8-xip OTA candidate, and the HIL
runner on r8-xip. The V1 rows cover each image's boot.

## Not changed

- `tools/hil.py` image selection (V7). Its affected-path rule now names
  `tools/s3_images.py` for the bare-bench suite.
- `.vscode/tasks.json`: the flash tasks call `normal`/`debug` and so get the
  default r8-xip, while `Firmware build`, `menuconfig` and `size`
  (`tools/dev.py`) stay on the generic `build/`. Documented in
  `docs/development.md` (VS Code tasks) and `dev.py`'s help; V4 or V8 can
  give the tasks an image input.
- An XiP image's bench_fw directory keeps its `sdkconfig` between runs, as
  every bench_fw directory does; `check_config` refuses a stale one with the
  fix in its message.
