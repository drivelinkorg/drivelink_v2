# SIM8 — The S3 image in QEMU

[Roadmap](roadmap.md#sim8--the-s3-image-in-qemu) · Design [§9](design.md#emulators) · Decisions D-10, D-28,
D-47 to D-50 · [Trial T-1](audit-external-tools.md#t-1-s3-in-espressifs-qemu).

Part 1 is written in a cloud session and checked by CI. Part 2 needs the user's PC, but no board. No firmware source,
wire format or safety rule changes. About 1,000 changed lines (*estimate*).

## Facts checked (2026-12-29)

- Release `esp-develop-9.2.2-20261109` of `espressif/qemu` holds
  `qemu-xtensa-softmmu-esp_develop_9.2.2_20261109-x86_64-linux-gnu.tar.xz`, 16,006,136 bytes. GitHub's SHA-256 is that of the
  trial: `fbc3bffa9fa71192847969a627a584aabe2e86d85bed4902a096ff06c2b8a815`.
- The Dockerfile of ESP-IDF v5.5.2, from which `espressif/idf:v5.5.2` is built, is based on Ubuntu 24.04 and installs `libglib2.0-0`,
  `libpixman-1-0`, `libsdl2-2.0-0` and `libslirp0` for QEMU, and also ESP-IDF's own QEMU, `20250817`. The tests never use that one.
- Nothing builds the bench image in CI today. `tools/bench_fw.py` builds it on the PC and holds its options and config check.
- `ota_smoke.py` needs a second image with another ELF hash. The generic bench image is one, with the same image name.
- On `main` (run 52345905880) `firmware-package` took 136 s, a row of `firmware` 79 s and the longest job, the Windows
  host tests, 471 s.

## Part 1, cloud session

1. **Runner.** `tools/qemu_s3.py` with its pin in `tools/qemu_s3.json`.
   - It fetches QEMU through `tools/pinned_download.py` into `~/.cache/drivelink/`, as `tools/tidy.py` does, and starts exactly
     that program, never one from `PATH`. If the program doesn't start, it names the missing libraries and the packages.
   - It writes the 4 MB flash image from the parts at the offsets that the build recorded (`flash_args.json` of a package,
     `flasher_args.json` of a build), with `0xFF` in the gaps. It refuses a part that doesn't fit or overlaps.
   - Each test gets its own copy of the flash and its own QEMU, with the command line of T-1. The smoke that opens a serial
     port gets a PTY, the others TCP on a free port of `127.0.0.1`.
   - It waits until the device answers, has a time limit for each test and always stops its QEMU, also after an error or Ctrl+C.
   - It never repeats a failed test. Of each failed test it keeps the output, the CLI transcript and QEMU's messages under
     `build/qemu-s3/`, and it prints one line with the time for each test. All tests run even if one fails.
   - `--only` selects tests. How many run at once is a default measured on CI's machine: the 1 s command watchdog
     doesn't forgive an overloaded one.
   - Tests: `tools/tests/test_qemu_s3.py`, without QEMU: the image layout and its refusals, the command line, the pin, the
     choice of tests, a failing test, a time limit, and that no process is left.
2. **The four tests,** unchanged:

   | Test | Image |
   |---|---|
   | `host/test/hardware_smoke.py` | generic release image |
   | `host/test/capture_smoke.py --expect-psram` | generic release image |
   | `host/test/ota_smoke.py` | generic release image as baseline, generic bench image as candidate |
   | `firmware/test/uart_comm/smoke_core_firmware.py --safe-mode` | generic bench image |

   If a test fails in QEMU for a reason of the emulator, no assertion gets looser: stop and ask the user.
3. **Checks** in `tools/validation/`:
   - `fw-s3-bench`: the generic bench image at zero warnings, with the options and the config check of
     `tools/bench_fw.py`, not a copy of them. It uses the same build folder, so it takes a lock on it.
   - `qemu-s3`: builds the CLI without the GUI, then runs the runner on the output of `fw-s3-package` and `fw-s3-bench`, which it comes `after`.
     On Windows it runs through WSL as `agent` does. Its inputs are the S3 firmware's, the runner and the scripts that the
     four tests load. The host library and the CLI aren't inputs (D-47); the comment there says why.
   - Tests in `tools/tests/validate_tests/`: a firmware file, a smoke test and the runner select the job, a file of the host library alone doesn't, a draft runs it.
4. **CI** (`ci.yml`, `CI_JOBS`):
   - `firmware` gets a second row for `fw-s3-bench` and uploads what the runner needs from it.
   - New job `qemu-s3` in `espressif/idf:v5.5.2`, `amd64`, needs `firmware` and `firmware-package`, takes both artifacts, builds the CLI
     with the compiler cache and runs the check. It is in `ci-passed` and in the release conditions, has a time limit, and uploads
     `build/qemu-s3/` when it fails.
5. **Docs.** `docs/qemu.md`: how to run it, how to read a failure, how to move the pin, and **what a pass doesn't show**: timing,
   outputs, encoders, SPI and I2C, the task watchdog (P-7), the serial bit rate (P-8), real flash timing and power loss, whether the crash counter in RTC memory survives a
   reset on the chip, the stack floor, PSRAM other than octal, and the XiP images. Its line in `docs/README.md`; the checks, jobs and selection in
   `docs/development.md`; the check names in `.vscode/tasks.json`; `docs/cloud.md` if a cloud session can run it.
6. **Proof** (D-50). A temporary workflow, `.github/workflows/sim8-proof.yml`, added in a commit of its own once the job is green:
   - ten clean runs, each on a machine of its own, all of which must pass;
   - three runs with a fault planted by a step on the CI machine, never in a commit. Each fault must match its text exactly once, build, and fail the named
     test by an assertion or a refused command, not by a build error:

   | Fault in `firmware/platforms/esp_idf/core_os/src/` | Must fail |
   |---|---|
   | Storage, `kv_store_idf.cpp`: `KvStore::set` reports success and stores nothing | `hardware_smoke.py` |
   | OTA, `ota_idf.cpp`: `Ota::confirm` returns success without marking the app valid | `ota_smoke.py` |
   | Crash counter, `kv_store_idf.cpp`: `storeCrashCount` stores `count` as its check value, so it reads as 0 | `smoke_core_firmware.py --safe-mode` |

   A fault that goes unnoticed is a finding for the user, not a reason to pick an easier one. The exact replacements, the results and the run's link go
   into the PR. Then the workflow is removed in a commit of its own.
7. **Review** by a subagent with `/review-pr`, and its findings fixed. If a fix changes the runner, a test, an image or the job, step 6 is repeated.

## Part 2, the user's PC, no board

No inventory, lock, hardware log or approval is involved.

- **B0.** In Windows: `python tools/validate.py --only fw-s3-package fw-s3-bench qemu-s3`. All four tests pass in WSL.
- **B1.** `python tools/validate.py --only qemu-s3 --force`: it passes again, starts the pinned QEMU from the cache without a download, and
  leaves no QEMU process in WSL. The times of the four tests go into the PR.

## Gate

The affected CI jobs. `ci:full` once, on the last commit of Part 1.

## Exit criteria

- The ten clean runs pass, and each planted fault fails its named test.
- The PR names the time of the new job and of the whole run, and the job adds at most 5 min to the median CI time of a PR (D-10).
- No firmware source differs from `main`, no assertion of the four tests changed, and the temporary workflow is gone.
- B0 and B1 pass.
