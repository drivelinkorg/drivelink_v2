# The ESP32-S3 images in QEMU

`tools/qemu_s3.py` boots the real ESP32-S3 images in Espressif's QEMU and runs smoke tests on
them, four of them unchanged from the bench. The CI job `qemu-s3` does so on every pull request that touches the S3 firmware, one of the
tests, the runner or the code that flashes over a cable, drafts included (simulation/D-47). It replaces no bench run:
[what a pass doesn't show](#what-a-pass-doesnt-show) is at the end.

| Test | Script | Image | Shows |
|---|---|---|---|
| `hardware` | `host/test/hardware_smoke.py` | generic release image | Descriptors, layout, typed values, SAVE, reboot and reload from NVS, actions, status and diag |
| `capture` | `host/test/capture_smoke.py --expect-psram` | generic release image | The capture ring in PSRAM, triggers, the done event, ABORT |
| `ota` | `host/test/ota_smoke.py` | generic release image, updated to the generic bench image | Refused, interrupted and complete updates, confirm, rollback, the way back |
| `safe-mode` | `firmware/test/uart_comm/smoke_core_firmware.py --safe-mode` | generic bench image | Three crashes, safe mode, recovery |
| `older` | `host/test/older_core_smoke.py` | the released v0.3.2, updated to the generic release image | Update, confirm and rollback from core v12, with a saved name, motor parameters and a BNO055 |
| `cable-blank` | `host/test/cable_qemu_smoke.py` | erased flash, then the generic release package | `firmware recover --port` through the chip's ROM loader, cut in the app and completed by another run |
| `cable-parts` | the same | generic release image, with a damaged part | A cut in the bootloader, the partition table and the choice of the slot, each repaired with the saved name kept |
| `cable-settings` | the same | generic bench image, then the release package | An update by cable that asks for the buttons and keeps the saved name |
| `cable-erase` | the same | generic release image | A full erase: the saved name is gone |

The XiP images aren't run (simulation/D-48).

## Run it

```bash
python tools/validate.py --only fw-s3-package fw-s3-bench qemu-s3   # build both images and the CLI, then run
python tools/validate.py --only qemu-s3 --force                     # run again on the images that are there
```

On Windows the last check runs in WSL (simulation/D-49), and the images build in Windows. `validate.py affected`
adds both builds whenever it selects `qemu-s3`. `--only qemu-s3` alone builds nothing: it takes the newest package in
`build/firmware` and the bench image that is there. The first line of `build/validate/qemu-s3.log` names both.

The runner alone takes a CLI that is already built, one test, or another image:

```bash
python3 tools/qemu_s3.py --cli host/superbuild/build/linux-no-gui/cli/drivelink-cli --only capture
```

- **Needs** Linux on x86-64, the packages of `tools/setup_linux.sh agent`, `python3-serial`, and the
  libraries that QEMU loads: `libgcrypt20`, `libglib2.0-0`, `libpixman-1-0`, `libsdl2-2.0-0` and `libslirp0`. When
  one is missing, the runner names its package, and the check is `UNAVAILABLE` before it builds anything.
  `python3 tools/qemu_s3.py --check` asks only for these.
- **QEMU** comes from the pin in `tools/qemu_s3.json`. The first run downloads 16 MB to
  `~/.cache/drivelink/qemu-xtensa`. The runner never starts another one, such as the older one of ESP-IDF.
- **v0.3.2** comes from its release, by the pin in `tools/qemu_s3_older.json`, and is kept in
  `~/.cache/drivelink/older-firmware` (distribution/D-54). Its flash has 16 MB, for its partition table.
- **Each test** gets its own QEMU and its own copy of the 4 MB flash, built from the parts at the offsets that the
  build recorded. The safe-mode test opens a serial port and gets a pseudo terminal, the others TCP on
  `127.0.0.1`.
- **The cable tests** start QEMU themselves: in the ROM loader, as with BOOT held, and then the firmware. They take `drivelink-cli-test`, which
  is built beside the CLI, and the zip of the release package. QEMU needs a file for the emulated eFuses in the loader (`loader_options()`): without it
  most starts crash.
- **Two run at a time** (`--jobs`). Each test
  keeps almost one CPU busy, and on an overloaded machine a command comes later than the firmware's 1 s command
  watchdog allows.

## Read a failure

The runner prints one line for each test, and for a failed one the end of its output. No test is repeated, and a
time limit counts as a failure. `build/qemu-s3/<test>/` keeps the files, which CI uploads as `qemu-s3-failures`:

| File | Holds |
|---|---|
| `output.txt` | What the smoke test printed. It ends with the traceback of the assertion or the command that failed. Many assertions have no text of their own, so read the line of code above `AssertionError` |
| `cli.jsonl` | The CLI calls of the test, one JSON object for each line with the last 8,192 characters of the answer, up to 8 MB (not for `safe-mode`, which has its own client) |
| `save-failures.jsonl` | Only if a SAVE failed: those calls |
| `qemu.txt` | QEMU's own messages |
| `probe.txt` | Only if the device never answered: the last try to reach it |

- **`ota` over its limit:** it raises its first error only after it has tried to restore the image, which can take
  longer than the limit. Then `cli.jsonl` has the call that failed, and `output.txt` may not name it.
- **The test is right and the firmware broke:** the same script on a board shows it too ([bench.md](bench.md)).
- **`the device did not answer`:** the image doesn't boot. Look for a change to the start-up, the partition table or
  the sdkconfig.
- **`Disarmed` or a command timeout, and it passes with `--jobs 1`:** the machine was overloaded.
- **Never loosen an assertion** of a smoke test for QEMU. If the emulator is the cause, ask the user.

## Move the pin

1. Pick a release of [espressif/qemu](https://github.com/espressif/qemu/releases) and take its
   `qemu-xtensa-softmmu-...-x86_64-linux-gnu.tar.xz`.
2. Put its version, address and SHA-256 in `tools/qemu_s3.json`. Compare the hash with the one GitHub shows.
3. Run `python3 tools/unit_tests.py test_qemu_s3`, then let CI run the job. The new version gets its own
   cache folder.
4. Read its release notes for the gaps below, and correct the list.

## What a pass doesn't show

- **Timing.** Loops overrun on an idle PC, and capture samples come irregularly. The capture test checks neither
  over TCP.
- **Outputs and encoders.** MCPWM and PCNT have no model, and neither has the GPIO matrix.
- **SPI and I2C,** and so the IMU and the aux link.
- **The task watchdog.** It never fires, even when the firmware stops feeding it (probe P-7 of the
  [trial](../plans/simulation/audit-external-tools.md#t-4-fault-probes)).
- **The serial bit rate.** A wrong rate goes unnoticed (probe P-8).
- **Real flash:** its timing, wear and a power loss during a write.
- **The crash counter on the chip.** QEMU keeps RTC memory over a reset. Whether the chip does is for the bench.
- **The stack floor.** Free stack differs from the board's by up to 500 bytes.
- **PSRAM other than octal,** a board without PSRAM, and **the XiP images**.
- **USB,** the RTC watchdog and the device ID, which reads as zeros.
- **The automatic reset** over DTR and RTS, and a real serial port.
