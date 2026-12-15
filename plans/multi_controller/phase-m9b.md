# M9b — H723 packaging, bench tools and the runner over OTA

Approved on 2026-12-14. M9b uses M9a's OTA path on the bench: a packaged
H723 build, `bench_fw.py h723` updating a running board over OTA with ROM
DFU as the fallback (D-146), and the HIL runner flashing, switching and
restoring the H723 over OTA. It also lifts the M8 pre-OTA checks that now
refuse every H723 board running the M9a app.

Base: `origin/main` at `8c7261d` (M9a merged as #278). #274 and #275 merged
into `esp32s3_images`, not main, and that branch rewrites `bench_fw.py`,
`hil.py`, `package_fw.py` and the validation checks. Tarun chose to start
now on main with the H723 code in new files and small hooks in the shared
ones (D-148), so the later merge of `esp32s3_images` meets few conflicts.
Estimated size is 1,200–1,600 changed lines. Difficulty 6/10, importance
7/10.

No wire change and no firmware behaviour change. The H723 package stays out
of releases while `DRIVELINK_H723_RELEASE_ARTIFACT` refuses distribution; it
is a development package.

## Steps

1. **H723 package.** A new `tools/package_h723.py` (S3 stays in
   `package_fw.py`) reads the normal build in
   `firmware/targets/stm32h723/build` and checks: the app's stamped
   descriptor (MCU kind 3, board 4, version equal to `version.full()`, ELF
   SHA-256 equal to the app ELF's), the loader and app sizes against
   `memory_map.json`. It writes
   `build/firmware-h723/drivelink-h723-firmware-<version>/` with the loader
   and app `.bin` and `.elf`, `memory_map.json`, `flash_args.json` (origins
   and files), `README.txt` (ROM DFU with `STM32_Programmer_CLI`, OTA with
   `drivelink-cli ota-upload`, recovery, and that the shared USB IDs make it
   a development package), `LICENSE.txt`, `NOTICE.txt`,
   `THIRD_PARTY_NOTICES.txt` and `SHA256SUMS`. A `fw-h723-package` check
   configures and builds the normal app, then packages; it shares the build
   directory lock with `fw-h723` and runs in the same CI job. No artifact
   upload. Tests: `tools/tests/test_package_h723.py` (descriptor and size
   refusals, the file set, sums, README text) and the validation tests for
   the new check, CI job and inputs.
2. **`bench_fw.py h723` over OTA.** A new `tools/h723_ota.py` holds the OTA
   writer: a preflight (identity, disarmed, OTA idle with an uncommitted
   upload aborted, no pending confirmation, capacity at least the image),
   `ota-upload` with a generous timeout, then a check that the board runs
   the uploaded ELF, confirmed, with equal running and boot slots. It
   returns the new running slot. A board that is not reachable or whose
   app cannot take OTA (capacity 0, no answer) raises `OtaUnavailable`, and
   the caller falls back to `H723Flash` (reboot-to-loader plus DFU). An
   upload that started and then failed is not retried over DFU silently:
   it reports the OTA state and stops. `bench_fw.py h723 --app-only
   --via-port` uses OTA first; `--dfu` forces DFU; the full, loader-only,
   startup-test and erase flashes stay on DFU. `H723Flash` accepts the
   current logical slot (0 or 1); a DFU write keeps it, because the loader
   adopts the image without flipping the generation bit. Tests in
   `tools/tests/test_bench_fw.py` with a fake CLI.
3. **HIL runner over OTA.** `safety.checked_board` and `hil.restore_board`
   drop the M8 capacity-0 and slot-0 checks for the H723. The runner's H723
   flash is the OTA writer with the DFU fallback. A write returns the
   running slot it leaves; `GuardedFlash` writes it into the recovery
   record, and `Run.switch`, `Run.restore` and `restore_board` carry it, so
   pytest's `--image-slot` and the final checks expect the flipped slot.
   `recover` uses the same writer. Tests in `tools/tests/hil/` for the slot
   flip, the record update, the DFU fallback and recovery after a run that
   flipped the slot.
4. **Docs and plans.** `docs/bench.md` (M9b steps), the hardware checklist's
   M9b entries, `host/test/bench/README.md`, the H723 README (package and
   update sections), `docs/development.md` (the new check), design §10 and
   §11 for the split tools (D-148).
5. **Review, CI, then the bench.** An independent review of the whole diff
   with the findings fixed, every CI job green with `ci:full`, then the
   bench runs below go to Tarun.

## Gate and exit criteria

- While iterating: `hil-unit`, `gen` (validation tests), `fw-h723` and
  `fw-h723-package` where the Arm toolchain is available, `quick` before
  pushing. The PR runs with `ci:full`.
- Exit: every CI job green at zero warnings, the bench runs below passed or
  deferred with named follow-ups in the
  [hardware checklist](../hardware-checklist.md), rows in the
  [hardware log](../hardware-log.md), numbers in the PR description.

## Bench runs (Tarun's PC and the WeAct, unloaded and pinless, H723 lock held)

1. `python tools/validate.py --only fw-h723-package` once on Windows.
2. `bench_fw.py h723 --app-only --via-port COMx` with a different build
   already on the board: OTA, the slot flips, the new ELF runs confirmed.
   With `--dfu`: DFU path, slot unchanged.
3. One H723 HIL run that starts from a different build, so the runner
   updates over OTA, runs the H723 cases and restores; the recovery record
   is cleared.
4. Note the install time against the host's 30 s reconnect window; a
   timeout here becomes a follow-up, not a change in this phase.
