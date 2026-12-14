# Phase V7 — HIL runner support

[Design](design.md) §10 · [Roadmap](roadmap.md#v7--hil-runner-support) ·
[Status](status.md)

Branch `esp32s3_images-phase-V7`, cut from `esp32s3_images` at `d641915c`
(V2 merged), PR into `esp32s3_images`. As in V1 and V2, the phase ran
without a planning stop; the choices below are listed for the independent
review. Code only: every real run of the runner is in the
[hardware checklist](../hardware-checklist.md#esp32-s3-images-v7-hil-runner-on-both-images) for V9.

## Steps

1. **Runner images.** The test markers keep their images (`normal`,
   `bench`, `hil-app`). The runner adds `generic`: the normal firmware built
   on the generic S3 image. `BUILDS` maps each runner image to its
   `bench_fw.build_app` mode and S3 image: `normal` and `bench` on r8-xip
   (named, not taken from `bench_fw.DEFAULT_IMAGE`), `hil-app` unchanged,
   `generic` as `normal` on `generic`. The partition table comes from the
   r8-xip normal build; every S3 image shares the 4 MB table.
2. **Which cases run on generic.** `run_images(case, suite, kind, generic)`
   gives each collected case its runner images in order. A nightly adds
   `generic` to every normal-image S3 case (bare and fixture alike); a
   `bare` or `bare-bench` run with `generic` adds it to the bare
   normal-image cases. `bench` and `hil-app` cases never run on generic, and
   nothing changes on the H723. Rows carry the runner image, so a case run
   on both images has two rows.
3. **Run order and pytest.** Groups run in `BUILDS` order, so generic comes
   after the full r8-xip suite, then the restore flashes the r8-xip normal
   image back. A generic group runs pytest with `--image normal` and the
   generic build's SHA. Every S3 group passes `--firmware <S3 image>`, a new
   harness option that `session.json` and `deferred.json` record. The OTA
   case is deferred on generic ("OTA runs from the r8-xip normal image only"):
   its baseline must be the r8-xip normal build, so generic groups get no OTA
   arguments. Stack marks from generic are checked against the `normal` map
   and kept under `generic` in the report.
4. **Changed-path selection.** `AFFECTED_GENERIC` lists what differs between
   images (design §10): the image fragments (`sdkconfig.defaults`,
   `sdkconfig.r8-xip`, `sdkconfig.r2-xip`; not the bench and debug overlays,
   never built on generic) and `partitions.csv`; `core_os_idf.cpp` and
   `core_os/capture_memory.hpp`; the pin-group logic, which is every file
   V5 changed to take the closed groups (`core_os/memory.hpp`, `core`'s
   `boot`, `core_config`, `core.cpp`, `link_settings`, `layout_validation`,
   `pending_layout`, the BNO055 bus checks) and the S3 hwcaps inputs
   (`S3_HWCAPS`: the S3 board and MCU definitions and sources, the pin and
   checker code, and the generator `tools/hwcaps/model.py` and
   `emit_cpp.py`); and `tools/bench_fw.py` and `tools/s3_images.py`. A match
   sets `generic` in the selection, which `run --affected` passes on and
   `hil.py affected` prints (S3 only). `S3_HWCAPS` were not HIL paths before;
   they now select the `bare` suite. The rest of `core` stays on r8-xip only.
   `run --generic` asks for the same on `--suite bare` or `bare-bench`; the
   H723 refuses it before taking the lock.
5. **Release check.** `hil.py release-check [REV]` looks in the run folders
   beside the lock for a nightly of that commit (default `HEAD`) that
   `review` accepts, ran unfiltered (reports now record `--only`) from a
   clean checkout, passed, and passed on `generic` every normal-image case
   that passed on `normal` (r8-xip), the OTA case aside. It prints the run,
   or exits 1 with the reason for each nightly of that commit it found,
   invalid reports included. It checks the S3 only; the H723 nightly is
   unchanged. It is a manual step before a tag: no workflow runs it.
6. **Docs.** `docs/bench.md` (runner and recovery), `docs/development.md`
   (suites and the step before a release tag),
   `plans/hil_automation/status.md` (a note).

## Tests

- `tools/tests/hil/test_runner.py`: selection for each new path rule (both
  images, r8-xip only, mixed, H723), `run_images` for every suite with and
  without `generic`, the OTA deferral and the H723 refusal, a mocked nightly
  (builds, group order, pytest `--image`/`--firmware`/OTA arguments, flashes,
  a generic failure and rerun, rows, the recovery record and the restore
  image), the release check (each way a report fails, then a passing one, and
  the CLI), the `--generic` flag, and `--firmware`'s choices against
  `s3_images.IMAGES`.
- The existing nightly test now expects the generic rows.
- `host/test/hil/tests/test_harness_unit.py`: `--firmware` is recorded.

## Deferred to V9

Every real run: nightly on both images, a changed-path run on generic, the
release check on real reports, and generic's stack marks.
