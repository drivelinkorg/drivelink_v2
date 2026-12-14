# M9a — H723 bootloader and OTA backend

Approved on 2026-12-14. M9a gives the H723 over-the-air updates with the
S3's contract ([ota.md](../../docs/protocol/ota.md)): BEGIN, WRITE and FINISH
over the link, REBOOT, the new image boots pending confirmation, CONFIRM
keeps it, and the next reset without CONFIRM rolls back. A power cut at any
point of an install or a rollback leaves a board that finishes the job at
the next boot. ROM DFU stays the recovery path. This implements D-42, D-71,
D-108 and D-139 to D-146, and replaces D-121's capacity-0 stub.

Base: `origin/main` at `bf09b92`. M7 and M8 are merged. M9 is split (D-139):
M9a is the loader, the shared update library and the app backend; M9b is
packaging, `bench_fw.py` and the runner over OTA, and starts after M9a and
the open #274 and #275 merge. Estimated size is 3,500–4,000 changed lines.
Difficulty 9/10 reflects power-cut correctness without a debugger;
importance 9/10 reflects that every later H723 phase updates through it.

No wire change. Option bytes are not written. The H723 package stays out of
releases while `DRIVELINK_H723_RELEASE_ARTIFACT` refuses distribution.

## Steps

1. **Shared update library.** A new pure C++ component
   `firmware/components/fw_update/` (D-142) with no platform includes and a
   README:
   - abstract `UpdateFlash` (internal app region: read, erase sector,
     program, page size) and `UpdateStore` (NOR: read, program, erase
     sector) interfaces, a CRC32 and SHA-256 seam;
   - image checks: size against capacity, vector table (stack pointer in
     RAM, reset handler inside the app region), the app descriptor's MCU
     kind and board id, the SHA-256 over the stored bytes;
   - the boot-state journal (D-145): 256-byte records (one NOR page) with
     magic, sequence, CRC32 and a full state snapshot (phase, progress,
     generation bit, installed, staged and previous image size, CRC and
     SHA-256, the descriptor's ELF SHA-256, trial boots, last result),
     appended into two 4 KiB sectors of `boot_state` used ping-pong; the
     newest valid record wins and a torn record is skipped;
   - the install engine: Idle, InstallRequested, Backup, Program, Trial and
     Rollback, each step idempotent and journalled per 128 KB sector, so the
     next boot resumes where a power cut stopped it. One unconfirmed boot is
     allowed (D-141); the generation bit flips on a finished install and
     flips back on a finished rollback (D-140); a NOR copy is restored only
     when the journal shows an install or rollback in progress (D-144).
   - Tests (native): journal encode, decode, torn records, sector switch and
     sequence order; image checks; every engine path; fault injection that
     cuts power before and after every program and erase of both fakes, then
     reruns the engine until it ends, and checks that the board always ends
     on a verified image (the new one or the previous one) with a journal
     that agrees; a DFU-flashed app is adopted without a rollback.
2. **STM32 internal flash driver.** `firmware/platforms/stm32/flash/` with a
   README: unlock and lock, 128 KB sector erase, 32-byte flash-word
   programming with x32 parallelism, error flags (WRPERR, PGSERR, STRBERR,
   INCERR, OPERR) and their clearing, and double-ECC-error detection on
   reads (the read runs with bus faults ignored and checks `DBECCERR`, so a
   damaged word reads as an invalid image and never as a fault loop). Erase
   and poll code runs from ITCM (`.ramfunc`) and refreshes `IWDG1`, for
   boards with a hardware watchdog. The hardware CRC unit is wrapped here
   for the per-boot check (D-143). Before writing it, check the program,
   erase and ECC sequences against RM0468 and record what was checked in
   the PR. Tests: the pure word and sector arithmetic natively; the rest on
   the bench.
3. **Grown loader.** `bootloader/main.cpp` brings up OCTOSPI1 and the NOR
   with the existing `octospi/` and `nor/` drivers at a loader prescaler for
   HSI 64 MHz, runs the engine before the startup guard (a changed image
   clears the guard's counters), and only then launches. New LED codes for
   install, rollback, rejected image and NOR failure join `led_code` and the
   H723 README. A NOR that does not answer falls back to today's behaviour
   (launch a valid internal app, otherwise hold at 2 blinks). The linker
   gains `.ramfunc` in ITCM, copied by `loader_startup.s`. A CMake check
   keeps the loader under 96 KB. Tests: native tests of the boot policy
   additions; `fw-h723` builds the loader at zero warnings.
4. **App OTA backend.** `ota_stm32.cpp` becomes real: the NOR `Storage`
   from `kv_store_stm32.cpp` moves to a shared header and exposes the
   `staging` and `boot_state` partitions under the one mutex. BEGIN erases
   staging sectors as writes advance; WRITE programs; FINISH reads back the
   SHA-256 and the descriptor; select appends InstallRequested; STATUS
   reports capacity 917,504, the logical running and boot slots, and
   pending confirmation from the journal; CONFIRM appends Confirmed;
   `otaImageUnconfirmed()` reads the journal. `otaErrorCategory` maps NOR
   and journal errors. D-121's unsupported paths go. Tests: native tests of
   the journal view the app uses; `fw-h723`.
5. **Host, docs and plans.** Host tests that an H723 image passes
   `otaImageDescriptor` and the upload preflight and that the workflow
   accepts the logical slot flip (no host code change is expected; any
   needed fix lands here). `docs/protocol/ota.md` (H723 slots, capacity, the
   D-121 paragraph), the H723 README (flash and NOR use, LED codes, update
   and recovery flow), the `core_os` and `stm32_boot` READMEs,
   `docs/bench.md` (M9a bench steps), and the hardware checklist's M9a
   section with pass criteria.
6. **CI green, then the bench.** Push, get every CI job green with `ci:full`,
   then hand Tarun the bench runs below.

## Gate and exit criteria

- While iterating: `native`, `fw-h723` (CI's pinned toolchain is the real
  gate; a local Ubuntu Arm GCC is used only to compile), `host-win` on CI,
  `quick` before pushing. The PR runs with `ci:full` (roadmap M9 gate).
- Exit: every CI job green at zero warnings, the bench runs below passed or
  deferred with named follow-ups in the
  [hardware checklist](../hardware-checklist.md), rows in the
  [hardware log](../hardware-log.md), numbers in the PR description.

## Bench runs (Tarun's PC and the WeAct, unloaded and pinless, H723 lock held)

1. Flash the M9a loader and app through ROM DFU.
2. OTA a second build with auto CONFIRM; STATUS shows the new ELF and the
   flipped slot; a reboot keeps it.
3. OTA with `--no-confirm`, then reset: the previous build runs.
4. Cancel an upload partway: STATUS, ABORT, ARM refused until clean, the
   retry succeeds.
5. Power cut (unplug USB) during the backup copy and during internal
   programming, and once during a rollback: the next boot resumes and ends
   on a verified image.
6. DFU recovery from an erased app: the loader holds at 2 blinks, K1 enters
   DFU, a reflash restores it.
7. M7 leftovers: loader 3-fault and 3-hang hold retests, standalone BOOT0
   recovery, `late-start` and `tim5-stall` retests, NOR scratch-erase reset,
   NCS, WP# and HOLD# checks, littlefs compaction.
8. Expected deferrals: the second flash variant (needs a board with the
   other part), blank-NOR first format (wipes the saved layout; ask first),
   a hardware-IWDG boot (needs an option-byte change; ask first).
