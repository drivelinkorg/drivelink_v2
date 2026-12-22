# Phase 10a — Aux bootloader on the F411

The F411 gets a bootloader of its own (design §8): it sits in its own flash
sectors, speaks the aux link's bootloader subset on the board's transport,
checks the app's SHA-256 before starting it, and installs an app streamed to
it through the new update messages of **aux link v4**. The app moves up to
make room and can ask to be replaced. DriveLink's `link.aux` learns to see an
aux in its bootloader. Nothing on the main drives an update yet: the core
family (core v15), the node's update job and the host stack are Phase 10b.
Design: [design.md](design.md) §5, §7, §8. Decisions: D-1 to D-22 and
D-23 to D-30 in [decisions.md](decisions.md). Agreed with the user on
2026-12-21.

## Starting

- 9d ([#334](https://github.com/drivelinkorg/drivelink_v2/pull/334)) is
  merged; read its PR description (Handoff, deviations). The branch is
  `aux_controller-phase-10a` from `main` at `3aae1b3d`; the draft PR into
  `main` holds the steps; resume from its first unticked step.
- **Part 1 runs in a cloud session** with no hardware: it writes the code
  and runs the local checks it can. **Part 2 runs on the bench PC** with
  `/bench-run <pr>`. The PR stays a draft until Part 2 passes.
- Run `python tools/doctor.py --for all` first. Run the checks whose
  toolchains the cloud has (at least `gen`, `native`, `aux-native`, `dup`,
  `hil-unit`; `aux-f411` and `aux-s3` if the Arm toolchain and ESP-IDF are
  there) and `python tools/validate.py affected` before each push. Add the
  `ci:full` label to the PR (workflow.md, Gate). Name in the PR what ran
  and what is left to CI; don't wait for CI.
- Read: [workflow.md](workflow.md), the 10a section of
  [implementation.md](implementation.md) with its Notes from earlier
  phases, design §8 and §13, [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md),
  the [common README](../../aux_controller/common/README.md) (its safety
  rules), the [runtime README](../../aux_controller/runtime/README.md),
  the [F411 target README](../../aux_controller/targets/stm32f411/README.md)
  with its `memory_map.json`, `linker/`, `src/main.cpp`, `src/clocks.*`,
  `src/*_transport.*` and `transport_glue.hpp`,
  [docs/protocol/aux-link.md](../../docs/protocol/aux-link.md) and
  `protocol/include/drivelink/protocol/aux_link/`, the
  [mod_aux_link README](../../firmware/components/mod_aux_link/README.md),
  the [fw_update README](../../firmware/components/fw_update/README.md),
  `protocol/include/drivelink/protocol/app_descriptor.hpp` and
  `sha256.hpp`, the [STM32 platform README](../../firmware/platforms/stm32/README.md)
  with `boot/`, `cortex_m7/`, `flash/`, `spi_v1_slave/`, `i2c_v1_slave/`
  and `slave_buffers/`, the H723 loader (`firmware/targets/stm32h723/bootloader/`,
  for its reset-cause, handoff and launch code), `tools/bench_fw.py` (F411
  section), `tools/version.py`, `tools/validation/plans.py`
  (`plan_aux_f411`), `host/test/aux_hil_bench.py`, `docs/bench.md` (the
  F411 sections), the [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md),
  and the `CLAUDE.md` files on the path of every file you edit.
- This phase changes the aux link (v3 → v4), agreed with the user (D-27).
  The core protocol, the host and the safety rules don't change; ask
  before changing one.

## Decisions taken while planning

- **D-23 Split.** Phase 10 splits into 10a (this phase: the aux side) and
  10b (core v15 aux-update family, the node's update job and bus handoff,
  the main-side update driver, the host stack). Phase 11 depends on 10b.
- **D-24 Streaming.** An update streams from the host through the main to
  the aux bootloader; the main stages nothing (design §13 resolved).
- **D-25 F411 layout.** Bootloader in sectors 0–1 (32 KB at
  `0x08000000`), the installed-image record in sector 2 (16 KB at
  `0x08008000`), the app in sectors 3–7 (464 KB at `0x0800C000`). The
  bootloader writes the record after an install checks out; `bench_fw.py`
  writes it for an app flashed over DFU. An update invalidates the record
  before its first erase, so an interrupted update leaves the aux in its
  bootloader, ready to be updated again.
- **D-26 Entry and window.** A running app enters the bootloader on the
  ENTER_BOOTLOADER request: it answers, and once its answer is acked it
  sets a request word in the shared `.noinit` block and resets itself. A
  hung app is reached by NRST: only an external pin reset (RCC_CSR
  PINRSTF with no POR, BOR, software, IWDG, WWDG or low-power flag) opens
  a **200 ms window** in which the bootloader answers as `program = 1`
  and stays if DriveLink sends ENTER_BOOTLOADER. Power-up, software and
  watchdog resets start a valid app at once.
- **D-27 Aux link v4.** New requests: ENTER_BOOTLOADER `0x07`,
  UPDATE_BEGIN `0x08` (size, SHA-256), UPDATE_WRITE `0x09` (offset,
  bytes), UPDATE_FINISH `0x0A`, UPDATE_STATUS `0x0B`, BOOT_APP `0x0C`.
  Every update request is answered at once: the bootloader erases,
  programs and verifies in slices between exchanges and reports progress
  in UPDATE_STATUS, which DriveLink polls, so no answer waits past the
  16-exchange stall limit (an erase of the whole app region takes 3.8 s
  typical, 7.6 s at most). The F411 app answers the update requests
  REJECTED (wrong state); the S3 aux answers all six UNSUPPORTED.
- **D-28 AuxInBootloader.** `link.aux` raises a new latched, `blocks_arm`
  diag code `AuxInBootloader` (argument: the hold reason) when HELLO
  reports `program = 1`; it sends no CONFIGURE, keeps the empty cyclic
  image and asks HELLO again every 1 s. A bootloader that is only in its
  reset window raises nothing. A diag code addition, no core version bump.
- **D-29 Bootloader shape.** Bare metal (no FreeRTOS), running from SRAM
  so it keeps answering exchanges during an erase, with no USB: one image
  per bus (`boot_spi`, `boot_i2c`; the I2C slave doesn't depend on the bus
  clock, so `boot_i2c` serves the 100 and 400 kHz apps). Its state is
  read over the link (HELLO, UPDATE_STATUS's hold reason,
  `AuxInBootloader`), and a launched app prints the bootloader's handoff
  on its own boot line; the LED is only a hint for a person, never a bench
  input. The H723 loader keeps no USB CDC line either.
- **D-30 Reuse.** The aux bootloader has its own single-image state
  machine in `aux_controller/bootloader/`, not `fw_update`'s NOR journal
  and rollback engine; it builds on `fw_update`'s `AppFlash` interface and
  CRC-32, and `protocol/`'s SHA-256 and app descriptor. The descriptor
  target check becomes one shared function both loaders call. The
  core-neutral parts of `cortex_m7/` move into a shared Cortex-M library;
  the F4 flash driver joins `firmware/platforms/stm32/flash/` beside the H7 one.

## Facts checked while planning

- DS10314 Rev 8, Table 45 (flash programming, x32 parallelism at
  2.7–3.6 V): word program 16 µs typical, 100 µs max; sector erase 16 KB
  250/500 ms, 64 KB 550/1100 ms, 128 KB 1/2 s (typical/max); mass erase
  4/8 s. The app region (sectors 3–7) erases in about 3.8 s typical and
  7.6 s at most; 1 KB programs in about 4 ms (25.6 ms max).
- The sector map (RM0383 Table 4) is the one `memory_map.json` already
  holds: 4 × 16 KB, 1 × 64 KB, 3 × 128 KB.
- Not reached (RM0383 is over the fetch size limit), so step 0 checks
  them: the RCC_CSR flags each reset source sets (whether a software or
  watchdog reset also sets PINRSTF, as the internal reset drives NRST);
  that a flash read or fetch stalls while an erase or program runs and
  SRAM code keeps running; the program and erase sequences and FLASH_SR
  error flags; SRAM contents across a pin, software and watchdog reset.

## Part 1 — code (cloud session)

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Name the commits `aux_controller 10a: <what>`.

0. **Facts.** Check against RM0383, DS10314, PM0214 and the errata sheet
   ES0287, and record each in the PR's "Facts checked" with its source and
   section: the four RM0383 items above; the FLASH_CR/KEYR/SR sequence for
   x32 sector erase and word program (PSIZE, SER, SNB, STRT, PG, the
   unlock keys, the error flags and how they clear); FLASH_ACR wait states
   at 96 MHz; VTOR alignment for an app at `0x0800C000` (PM0214); what the
   ROM DFU (AN2606, AN3156) writes and erases, so `bench_fw.py` can write
   the bootloader, record and app in separate steps; ES0287's flash items.
   Network access to st.com may be blocked in the cloud: use
   `vendor/cmsis_device_f4` and what can be reached, and list what could
   not be checked, with the value the code assumes, so Part 2 checks it
   in B0 and B1.
1. **Aux link v4** (D-27). In `protocol/include/drivelink/protocol/aux_link/`
   (a new `update.hpp` for the update bodies, beside `session.hpp`):
   - Link version 4 everywhere it is checked (the aux's HELLO, `link.aux`,
     the conformance suite).
   - ENTER_BOOTLOADER `0x07`: empty request and response.
   - UPDATE_BEGIN `0x08`: `size u32 | sha256[32]`, 1 ≤ size ≤ the app
     region. A BEGIN that repeats the active size and hash resumes (its
     answer carries `next_offset`); another one restarts.
   - UPDATE_WRITE `0x09`: `offset u32 | bytes`, up to 1020 bytes, a
     multiple of 4 except the last (padded with `0xFF` when programmed);
     only at `next_offset`, a duplicate wholly below it is acknowledged
     only if its bytes match flash (as OTA's rule).
   - UPDATE_FINISH `0x0A`: empty; starts the verification.
   - UPDATE_STATUS `0x0B`: `state u8` (Idle, Erasing, Receiving,
     Programming, Verifying, Installed, Error), `hold_reason u8`
     (Requested, Window, NoRecord, BadImage, Interrupted, None),
     `size u32`, `next_offset u32`, `erase_done u8`, `erase_total u8`,
     `error u8` (none, offset, hash, image, flash), `flash_sr u32`.
   - BOOT_APP `0x0C`: empty; refused (wrong state) without a valid record.
   - Every update answer starts with `status u8` (accepted, busy, offset,
     hash, image, state, flash): a request that arrives while the previous
     work is still running answers busy, and DriveLink polls STATUS.
   - The exact bytes are fixed here and in `docs/protocol/aux-link.md`
     (v4: a new "Bootloader and updates" section; HELLO's `program`
     field; REJECTED reason 2 for the app; the request table), with
     golden frames.
   - The aux apps: `aux_common::LinkSlave` answers the update requests
     UNSUPPORTED unless the target supplies a bootloader-entry hook; the
     F411 app supplies it and answers ENTER_BOOTLOADER only with no
     started configuration or every channel forced (otherwise REJECTED,
     wrong state), the update requests REJECTED, wrong state. Once its
     ENTER answer is acked it sets the request word and resets (the
     runtime's STM32 part; outputs go to reset state through the reset,
     D-11).
   Tests: codec round trips, exact lengths and malformed bodies in
   `protocol/test/`; golden frames; the link slave's hook, the refusals
   and the reset-after-ack in `aux_controller/test/native/` (the
   conformance suite's v4 cases).
2. **Shared Cortex-M and F4 flash** (D-30):
   - A shared Cortex-M library under `firmware/platforms/stm32/` (name it
     to fit, e.g. `cortex_m/`) takes the core-neutral parts of
     `cortex_m7/` (the vector-table jump, the fault trampolines, the ROM
     jump); `cortex_m7/` keeps the cache, MPU and SRAM retention parts and
     the H723 keeps its behaviour.
   - The F4 family in `firmware/platforms/stm32/flash/`: variable-sector
     geometry (pure, beside `geometry.hpp`), x32 sector erase started
     without blocking and polled, word program, read; an `AppFlash`
     (`fw_update/flash.hpp`) over a sector range; SRAM-resident
     (`.ramfunc`) erase, program and wait code. The README gains the F4
     sequences with their sources.
   - The descriptor target check (MCU kind, board ID, the descriptor
     scan) moves into one function in `fw_update` that the H723 engine
     and the aux bootloader both call.
   Tests: the F4 geometry natively (sector of an address, sectors of a
   range, program units) in `firmware/test/native/`; the moved check
   keeps `test_fw_update.cpp` passing; the H723 builds unchanged in
   behaviour.
3. **Bootloader pure part.** `aux_controller/bootloader/` (CMake,
   README, `include/`, `src/`), pure C++20 like `aux_common`, no platform
   headers:
   - The boot decision from the reset flags, the request word and the
     record: request → hold (Requested); pin reset only → window, then
     the app; no valid record → hold (NoRecord); record valid but the
     image's SHA-256 fails → hold (BadImage); else start the app. The
     SHA-256 covers the record's size; the time it takes goes in the
     handoff.
   - The image record: magic, format, size, SHA-256, CRC-32; records
     appended in sector 2, the newest valid one wins; an invalidating
     record (size 0) is appended before an update's first erase; a full
     sector is erased only then.
   - The update state machine (D-27): BEGIN invalidates and erases the
     sectors the size needs, one at a time, polled; WRITE programs in
     slices of at most about 1 ms of work between link services; FINISH
     reads the image back, checks its SHA-256 and its app descriptor (MCU
     F411 and the bootloader's own board ID, through D-30's shared check),
     then appends the record; BOOT_APP starts it by a software reset once
     its answer is acked, so the app starts from a clean reset. Errors keep the record
     invalid and the bootloader holding.
   - The handoff block in the shared `.noinit` area (magic, raw RCC_CSR,
     window taken, hold reason, SHA time in µs, bootloader version) for
     the app's boot line.
   - The link side: reuse `aux_common::LinkSlave` with no channels and
     the update hook if it fits (HELLO `program = 1`, empty cyclic
     images, CONFIGURE and START REJECTED wrong state); otherwise a small
     slave on the `protocol/aux_link` codecs. `dup` decides what counts
     as a copy.
   Tests (`aux-native`): the boot decision for every reset-flag
   combination; record append, newest-wins, torn and invalid records; a
   whole update against a fake `AppFlash` and a test master on the
   `protocol/` mailbox endpoint, with lost and repeated fragments; a power
   cut at every erase and program (the bootloader holds and a new BEGIN
   finishes); resume by a repeated BEGIN; a wrong offset, a bad SHA, a
   wrong MCU or board; busy answers while work runs; BOOT_APP without a
   record.
4. **F411 targets.**
   - `memory_map.json` (D-25): `boot`, `record` and `app` flash regions
     and a shared `.noinit` block (the request word, the handoff and the
     session words D-13 keeps today), excluded from both images' RAM.
   - The bootloader images `boot_spi` and `boot_i2c` (D-29): bare
     metal, copied to and run from SRAM, the 96 MHz clock setup shared
     with the app (`clocks.*`), the board's link pins and straps, the
     SPI v1 or I2C v1 slave through `transport_glue.hpp`, the link
     serviced from a polling loop with the transport's interrupts, no
     USB, IWDG kicked while waiting if the option bytes start it, the
     launch through the shared Cortex-M jump with the app's peripherals
     and interrupts as after reset. The LED shows a slow blink while it
     holds (a hint only).
   - The app images (`spi`, `i2c`, `i2c_100khz`, `hang`) linked at
     `0x0800C000` with VTOR set; the app descriptor (format 2:
     `appDescriptorPlaceholder`, the hwcaps MCU kind and the board ID,
     the image name) stamped after the build as the H723's is; the boot
     line prints the handoff (reset flags, window, hold reason, SHA time,
     bootloader version).
   Tests: `aux-f411` builds every app and both bootloaders with zero
   warnings and checks each fits its region; the boot decision and
   record code are the step 3 tests.
5. **`link.aux` v4** (D-28). The engine reads `program = 1`, asks
   UPDATE_STATUS for the hold reason, raises `AuxInBootloader` (new in
   `protocol/defs/diag_codes.yaml`, latched, `blocks_arm`, argument the
   hold reason) except for Window, sends no CONFIGURE, keeps the empty
   image and asks HELLO again every 1 s; an app's HELLO clears it. Run
   `python tools/gen/gen.py` and commit the outputs. Tests: the engine
   and the module natively (`test_aux_link_engine.cpp`, the conformance
   suite) for the hold, the window, the clear and ARM blocked; the
   generated docs.
6. **Tools** (the drivelink-tooling skill):
   - `plan_aux_f411` builds both bootloaders beside the apps; `aux-f411`'s
     description names them; `tools/version.py` covers the bootloader
     builds (`--check`).
   - `bench_fw.py f411` flashes the bootloader of the chosen image's bus,
     then the app and its record (made from the app `.bin`), each over
     ROM DFU, with `--no-record` and `--app-only` for the bench's hold
     cases; its cache check keeps refusing a folder built for another
     link.
   - `aux_hil_bench.py` gains `boot` (the boot line's handoff after a
     power-up, a software reset and an NRST pulse) and `hold` (the
     main's `AuxInBootloader` and its reason with no record, ARM
     refused, then cleared by a reflash).
   - Run `python tools/validate.py --only dup` and remove or accept what
     it reports.
   Tests: `bench_fw.py`'s and the validation tool's unit tests (the
   bootloader builds, the record file, the flash order, the options);
   `aux_hil_bench.py`'s unit tests for `boot` and `hold` on recorded
   samples.
7. **Docs and plans.** The bootloader README, the F411 target README
   (layout, images, handoff, flashing), the platform READMEs (shared
   Cortex-M, F4 flash), the common and runtime READMEs (the hook),
   `aux_controller/CLAUDE.md`'s F411 line, `docs/bench.md` (flashing
   bootloader, app and record; the `boot` and `hold` cases),
   `docs/protocol/aux-link.md` (step 1), design §8 if the build differs
   from D-25 to D-30, and the 10b section's Notes from earlier phases.
   Tests: none beyond the checks.

## Gate

The affected set plus `ci:full` (the `aux-f411` build plan and
`tools/version.py` change; workflow.md, Gate). `aux-f411` once locally on
Windows in Part 2 (B0). Name in the PR what ran locally in the cloud and
what is left to CI.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

The WeAct H723 (`COM10`) is the main with its M11 harness; the F411 Black
Pill (`COM13`) is the aux on its SPI and I2C wires from 9c/9d, its NRST on
the H723's PD10; the S3 aux stays on the I2C bus at 0x28. Unloaded board,
motor and driver supply off, shared lock held. Ask before each flash, each
run that drives pins and each NRST pulse (PD10 is wired, so the standing
approval doesn't cover it).

- **B0. Build.** `python tools/validate.py --only aux-f411` on Windows and
  `python tools/version.py --check`; check the facts step 0 could not
  reach.
- **B1. Boot over SPI.** With the main's aux buses idle, flash `boot_spi`,
  the `spi` app and its record with `bench_fw.py f411`. `boot` case: the
  boot line's handoff after a USB power-up, an NRST pulse and a software
  or watchdog reset where the bench can make one (the `hang` image's
  watchdog, if it resets; otherwise name it as reached only in 10b, by
  ENTER_BOOTLOADER and BOOT_APP) shows the raw RCC_CSR of each (this
  settles D-26's flag rule on the silicon), the window taken
  only for the pulse, SHA time recorded; every task above 1 KiB free.
- **B2. Window.** On an SPI layout, pulse NRST: `link.aux` sees HELLO
  `program = 1` with hold reason Window and raises nothing, then the app's
  HELLO and cyclic within about 200 ms plus the app's start. Repeat with
  the `hang` image: the window still opens before the hung app.
- **B3. Hold.** `bench_fw.py f411 --no-record`: the bootloader holds,
  `hold` sees `AuxInBootloader` with NoRecord and ARM refused; a corrupted
  app with a stale record holds with BadImage; a normal flash clears it.
- **B4. SPI regression.** On the relinked `spi` app: 9c's `steady`,
  `hello`, `reset` and the disarmed `closed-loop` (4096 B).
- **B5. I2C.** Flash `boot_i2c` and the `i2c` app: B1–B3 over I2C at
  400 kHz, `steady` and the straps at 0x30 (`peer` without the malformed
  part); then the `i2c_100khz` app under the same bootloader, `steady`
  with `--i2c-hz 100000`; leave the 400 kHz app.
- **Deferred to 10b** (its Part 2, from the roadmap's gate): updating the
  F411 from the host over SPI and over I2C, an interrupted update (host cut
  mid-WRITE, NRST mid-erase) and recovery, a hung app reached through the
  window, and the S3 paused and resumed on the shared I2C bus during an
  update. Add them to the hardware checklist with 10b named.
- One short row per run in the [hardware log](../hardware-log.md), the
  numbers in the PR, the [board state](../hardware-checklist.md#board-state)
  updated: the F411 left on `boot_i2c` with the 400 kHz app and its
  record, the S3 aux on its I2C image, the H723 on its normal layout,
  disarmed.

## Exit criteria

- The aux link is v4 on both aux apps and `link.aux`, with the update
  messages, their golden frames and their docs.
- The F411 boots through its own bootloader at `0x08000000`, starts the
  app at `0x0800C000` only after its SHA-256 checks out, opens the window
  only on a pin reset, and holds with a reason the main reports as
  `AuxInBootloader`.
- The bootloader's update path passes natively against a test master,
  including a power cut at every erase and program.
- `aux-f411` builds both bootloaders and every app with zero warnings;
  `bench_fw.py f411` flashes bootloader, app and record; `version.py
  --check` covers the bootloader.
- B0–B5 pass on the bench; the 10b checks are in the checklist.

## Size and ratings

About 4400 changed lines (generated outputs excluded): aux link v4 codecs,
the apps' hook and tests ~700, shared Cortex-M, F4 flash and the shared
descriptor check ~650, the bootloader pure part and its tests ~1300, the
F411 bootloader images, relink and descriptor ~700, `link.aux` and its
tests ~350, tools and their tests ~400, docs ~300. D 8, I 9.
