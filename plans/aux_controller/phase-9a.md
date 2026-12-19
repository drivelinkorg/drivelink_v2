# Phase 9a — STM32 platform for the F4, and the F411 skeleton

Makes the shared STM32 platform build for the F4 as well as the H7, moves
the H723's USB CDC transport into the shared platform, makes the ROM-DFU
flashing in `bench_fw.py` serve both boards, vendors ST's F4 CMSIS and LL,
and adds the `aux-f411` check with an F411 skeleton image: clocks,
FreeRTOS, the TIM5 µs clock, the IWDG and a USB CDC console heartbeat. No
aux link yet (Phase 9c). Design: [design.md](design.md) §7, §10, §11.
Decisions: D-1 to D-4, D-6 to D-9 in [decisions.md](decisions.md). Agreed
with the user on 2026-12-18; review fixes agreed the same day.

The board is a WeAct Black Pill F411CEU6 (D-1): 25 MHz HSE, USB-C on
PA11/PA12, LED on PC13, KEY on PA0, BOOT0 and NRST buttons. It is flashed
through the ROM USB DFU with `STM32_Programmer_CLI`, like the H723; there
is no SWD probe on the bench.

## Starting

- The plan commits that opened this phase are on both
  `aux_controller-phase-9a` and `aux_controller-phase-9b` (D-8). The draft
  PR into `main` holds the steps; resume from its first unticked step.
- **9b runs at the same time** on `aux_controller-phase-9b`. This phase
  owns `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`,
  `aux_controller/targets/stm32f411/`, `vendor/`, `tools/bench_fw.py`,
  `tools/version.py`, `host/test/bench/inventory.py` and the new check in
  `tools/validation/` and `.github/workflows/ci.yml`. Don't touch
  `aux_controller/common/`, `aux_controller/runtime/`,
  `aux_controller/targets/esp32s3/`, `firmware/platforms/esp_idf/`,
  `host/test/aux_hil_bench.py` or the seam headers in
  `firmware/components/mod_motor/` and `mod_servo/`.
- **Files both phases edit:** `aux_controller/CLAUDE.md` (9a adds the F411
  target line, 9b the `runtime/` rules), `aux_controller/test/native/CMakeLists.txt`
  (9a adds the F411 pure test, 9b moves tests), `tools/dup/baseline.yaml`,
  `tools/validation/checks.py`, `docs/bench.md`, `docs/development.md`.
  Keep each edit small and local. Whichever PR merges second takes `main`
  in with a merge; for `baseline.yaml`, take either side and rerun
  `python tools/dup.py update` rather than hand-merging.
- Read: [workflow.md](workflow.md), the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md)
  (step 7), [firmware/platforms/stm32/README.md](../../firmware/platforms/stm32/README.md)
  and the READMEs of `core_os/`, `gpio/`, `tim/`, `usb/` and
  `module_adapters/`, the [H723 target README](../../firmware/targets/stm32h723/README.md)
  and its `CMakeLists.txt`, `firmware/test/native/CMakeLists.txt` (which
  platform sources build natively), the
  [code_duplication workflow](../code_duplication/workflow.md) and
  `tools/dup/README.md`, `docs/bench.md` (STM32H723 bare-board checks,
  HIL runner, M7a, M7c), `docs/development.md` (checks before a PR,
  toolchain locations, CI), `tools/vendor.py` and `vendor/MANIFEST`, and
  the `CLAUDE.md` files on the path of every file you edit.

## Facts to check

Check these against the F411 datasheet (DS10314), RM0383, AN2606, the
Cortex-M4 headers in `vendor/cmsis_core` and the WeAct Black Pill
schematic, and record what was checked in the PR:

- The clock plan: 25 MHz HSE → PLL → 96 MHz SYSCLK with a 48 MHz USB
  clock; APB1 ≤ 50 MHz (48), APB2 96; the flash wait states at 96 MHz and
  3.3 V; the timer clocks (×2 when the APB prescaler is not 1).
- USB OTG FS on PA11/PA12 (AF10) with no VBUS pin wired on the board: how
  the device runs with VBUS sensing off.
- The ROM USB DFU on the F411: entry (BOOT0 high at reset), the HSE
  frequencies its USB DFU accepts (AN2606), and how the DFU serial that
  `STM32_Programmer_CLI -l usb` lists derives from the UID.
- The 96-bit UID address (`0x1FFF7A10`), the flash sector map (4 × 16 KB,
  64 KB, 3 × 128 KB), RAM (128 KB at `0x20000000`).
- TIM5 is 32-bit; TIM1–TIM5 and TIM9–TIM11 exist with the channels, RCC
  enable/reset registers and bus clocks the unit table gives them.
- The DWT cycle counter on the M4: the H723's `clock.cpp` unlocks it with
  `DWT->LAR`, which the Cortex-M4 `DWT_Type` doesn't have (the only `LAR`
  in `core_cm4.h` is the ITM's).
- The IWDG on the F4 (`IWDG`, not the H7's `IWDG1`): prescaler, reload and
  the LSI tolerance for the timeout.
- Board facts: HSE frequency, LED polarity on PC13, KEY on PA0, BOOT1/PB2
  pull-down.

Already checked in planning (vendored ST open pin data,
`vendor/stm32_open_pin_data/mcu/STM32F411C(C-E)Ux.xml`): USB OTG FS DM/DP
on PA11/PA12; TIM5 CH1–CH4 only on PA0–PA3; TIM1_CH4 only on PA11 (USB),
so TIM1 has three usable channels on this board.

## Part 1 — code

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Moves are `git mv` plus edits, so history
follows the files.

0. **Baseline images.** Before any code change, build the H723 loader and
   app at the plan commit with `DRIVELINK_VERSION_FULL` set in the
   environment to a fixed value (`cmake/DriveLinkVersion.cmake` takes it
   over git), and keep the stamped `drivelink_h723_loader.bin` and
   `drivelink_h723_app.bin` outside the repo. Steps 2, 3 and 4 compare
   against them with the same `DRIVELINK_VERSION_FULL`.
1. **F4 vendor sources.** Add ST's `cmsis_device_f4` and
   `stm32f4xx_hal_driver` (the LL headers and only the LL sources the
   target compiles, such as `stm32f4xx_ll_rcc.c` and
   `stm32f4xx_ll_utils.c`) and the CMSIS system template only if used,
   with `tools/vendor.py`, pinned in `vendor/MANIFEST` with their
   licences, untouched. Notices: the F411 target gets a `notices/` folder
   (`notices.json` and the generated `THIRD_PARTY_NOTICES.txt`) like the
   H723's, a `tools/dev.py` `NOTICES` entry, and a "F411 firmware notices
   are current" step in `tools/validation/plans.py` next to the H723's.
   Tests: `tools/vendor.py`'s manifest check; the notices check.
2. **Family-neutral STM32 platform.** No family `#ifdef` in shared
   sources: per-family differences go into small per-family files the
   target names, the way `tim/` names its unit table
   (`DRIVELINK_STM32_TIM_UNITS`).
   - A device-header shim: each target's `config/` provides
     `stm32_device.h`, which includes `stm32h7xx.h` (H723) or
     `stm32f4xx.h` (F411) and the LL headers the platform needs. The
     shared sources the F411 builds include it instead of `stm32h7xx.h`:
     `core_os/src/clock.cpp`, `core_os/src/timer_service.cpp`,
     `tim/src/timer.cpp` and the GPIO source.
   - `clock.cpp`: the DWT cycle-counter unlock (`DWT->LAR`, H7 only) and
     the TIM5 clock enable (`RCC->APB1LENR` on H7, `APB1ENR` on F4) move
     into a per-family hook.
   - `tim/src/timer.cpp` hard-codes `APB1LENR`/`APB1LRSTR` (lines ~72–91):
     each timer's RCC enable and reset registers come from the unit table
     instead. Add `tim_units_f411.cpp`: TIM1–TIM5 and TIM9–TIM11 (register
     base, RCC enable/reset, bus, channels, counter width, BDTR, encoder
     support), with the same CMSIS checks as `tim_units_h72x.cpp`.
   - `gpio/src/gpio_h7.cpp` becomes a common source (the GPIO register
     layout is the same on F4 and H7); the port clock enable
     (`RCC->AHB4ENR` on H7, `RCC->AHB1ENR` on F4) is a per-family file.
   - IWDG: the H723 starts the IWDG in `bootloader/main.cpp` and feeds
     `IWDG1` from `core_os/src/watchdog.cpp`, which also depends on
     `stm32_cm7` and `target_stm32h723::mem`. Add a small shared IWDG
     helper (start with a timeout, feed) over a per-family instance; the
     F411 starts and feeds through it, the H723's supervisor feeds through
     it, and the H723 loader may keep its own start. The supervisor logic
     stays H723-only.
   - Stays H7-only and is not built for the F411: `core_os`'s
     `core_os_stm32.cpp`, KV, OTA and crash-report sources, `cortex_m7/`,
     `flash/`, `octospi/`, `spi_h7/`, `i2c_v2/`, `usart/`, `bus_master/`.
     `drivelink_rtos_util` links `drivelink_stm32_boot` (for
     `timer_sample.hpp`); the F411 builds `stm32_boot` for it.
   - `module_adapters/` must build for the F4: the `aux-f411` check builds
     it as a library (with the F411 `tim`, `gpio` and hwcaps table) even
     though the skeleton doesn't link it yet; the F411 reserves TIM5 (the
     system clock) as the H723 does.
   - Tests: the native build compiles `gpio_h7.cpp` and `timer.cpp` into
     `stm32_tim_driver_tests` with stand-in `stm32h7xx.h` headers
     (`firmware/test/native/CMakeLists.txt` ~255): move them onto the
     shim, keep the H7 register-model tests passing, and add the same
     cases on the F411 unit table and port-clock file; a test that the
     F411 table's encoder timers match the hwcaps `stm32f411ceux` table.
     The H723 loader and app `.bin` match step 0's (record the comparison;
     explain any difference).
3. **Shared STM32 CMake.** `firmware/platforms/stm32/cmake/` gains
   functions (one `.cmake` module) for: the CMSIS/LL interface library of a
   family (include paths, the part define, `USE_FULL_LL_DRIVER`,
   `HSE_VALUE`), the FreeRTOS kernel library (ARM_CM4F port, heap_4), the
   `drivelink_rtos_util` library over `core_os` (clock, timer service,
   `TaskTimer`, task platform, `stm32_boot`), the tinyusb CDC device
   library (dwc2), and ELF finalize (bin, hex, map, size). The H723
   `CMakeLists.txt` calls them and keeps its own memory-map checks,
   loader/app targets, bench modes and stamping. Tests: the H723 builds
   with zero warnings and its `.bin` files match step 0's.
4. **USB CDC into `firmware/platforms/stm32/usb/`.** Move the H723's
   `UsbCdc` (`targets/stm32h723/src/usb_cdc.{hpp,cpp}`: the
   `drivelink::link::ByteTransport`, lifecycle, restarts, the
   `dcd_event_handler` wrap, the tinyusb callbacks) into `usb/` as a
   target-only library next to the pure `UsbLifecycle` (which the native
   build compiles, `firmware/test/native/CMakeLists.txt` ~173, and which
   stays pure). The family part (USB power and clock enable, the
   peripheral reset, the D-/D+ pin setup, the IRQ number and handler name,
   VBUS sensing) becomes a per-family file: H7 is OTG_HS in FS mode with
   `USB33DEN`; F4 is OTG_FS with VBUS sensing off. USB descriptors,
   `tusb_config.h` and the VID/PID identity stay per target. A target that
   links it also links `--wrap=dcd_event_handler` and provides
   `core_os::deviceIdentity()` (the H723's `device_identity.cpp`; the
   F411 gets its own over its UID). The H723 keeps its behaviour, task
   priority, stack and stats. Tests: the `usb/` native tests still pass;
   the H723 `.bin` matches step 0's or the difference is explained;
   behaviour on the bench (B0).
5. **Shared ROM-DFU flashing.** In `tools/bench_fw.py`, make the H723's
   DFU helpers board-parameterised (programmer discovery, `-l usb` listing,
   `parse_dfu_devices`, `select_dfu_device`, the DFU serial from a UID,
   waiting for the device) and add `bench_fw.py f411`: flash the F411 app
   over ROM DFU at `0x08000000` with verify and start, after the user puts
   the board into DFU (hold BOOT0, press NRST). Selecting the device: the
   F411 console's first line prints its UID and DFU serial (step 6); the
   command takes `--serial`, or uses the F411's inventory entry, and
   refuses when it can't tell the F411 from another DFU device (never
   picks the H723's). `bench_fw.py f411` holds an F411 bench lock like
   `h723` does, and `host/test/bench/inventory.py` gets an F411 entry
   (its USB ID, distinct from the H723's `0x1209:0x0010`, and its DFU
   serial). `--port`/`--programmer` and `--dry-run` like `h723`; `h723`
   keeps its options and behaviour. Tests: `tools/tests/test_bench_fw.py`
   (the shared helpers with both boards' parameters, device selection with
   an H723 and an F411 both in DFU, the `f411` command lines in dry-run)
   and the inventory tests.
6. **F411 skeleton target** `aux_controller/targets/stm32f411/`:
   - `CMakeLists.txt` on the shared CMake (step 3), `CMakePresets.json`,
     `memory_map.json` (one app region at `0x08000000`, 512 KB flash,
     128 KB RAM, main stack size), a linker script generated from it the
     way the H723 does, startup assembly, `config/` (`stm32_device.h`,
     `FreeRTOSConfig.h`, `tusb_config.h`, USB identity with its own PID).
   - A pure F411 clock plan in `include/` (PLL M/N/P/Q, bus prescalers,
     flash latency, checked at compile time like the H723's
     `H723ClockPlan` in `stm32_boot/clock_plan.hpp`; share its checking
     helpers rather than copy them) and the code that applies it; native
     test of the plan in the `aux-native` build (the target's pure parts,
     as the S3 target does).
   - `main`: clocks, the TIM5 µs clock and timer service, the IWDG, the
     FreeRTOS scheduler, the shared USB CDC, a console task that writes a
     first line (version, build id, UID, DFU serial) and then a heartbeat
     line once a second (uptime, free heap, each task's free stack), and
     blinks the PC13 LED; a fault handler that resets the MCU. The
     heartbeat task feeds the IWDG, so a hung task resets the board. No
     pin other than the LED and USB is touched.
   - A bench build mode, `DRIVELINK_F411_BENCH_STARTUP` (`off` or `hang`,
     in its own build directory, as the H723's), where the heartbeat task
     stops feeding the IWDG after a few lines, for B1.
   - Duplication: the F411's `FreeRTOSConfig.h`, `tusb_config.h`,
     descriptors, device identity and startup mirror the H723's. Share
     what can be shared (a common header the two configs include, shared
     descriptor code with per-target strings and IDs); what has to stay
     per target is accepted with `tools/dup.py accept` and a design §6
     category and reason (`existing` can't be used for new copies). Run
     `python tools/validate.py --only dup` at the end of steps 4 and 6.
   - README (layout, build, flash, console, bench mode, rules), and the
     target joins `aux_controller/CLAUDE.md`'s target list.
   - Tests: the clock plan's native test; the build (step 7).
7. **The `aux-f411` check.** Use the drivelink-tooling skill.
   `tools/validation/` (`checks.py`, `plans.py`, `ci_affected.py`): the
   check builds the F411 image and the F4 `module_adapters` library with
   zero warnings; its inputs are the target, `firmware/platforms/stm32/`,
   the shared components it builds, `vendor/` (F4 CMSIS/LL, FreeRTOS,
   tinyusb), `protocol/` and `hwcaps/`. Its CI step goes into the existing
   `fw-h723` job (same Arm toolchain); rename the job only if the tooling
   skill says so. `tools/version.py` covers the F411 image. Docs:
   `docs/development.md` (the check, build and flash commands, toolchain
   locations if they change), `firmware/platforms/stm32/README.md` and the
   READMEs of the parts that changed (both families, the per-family
   files), `docs/bench.md` (an F411 section: putting it in DFU,
   `bench_fw.py f411`, the console's COM port, the bench mode). Tests: the
   validation tool's tests (`tools/tests/validate_tests/`), one local
   Windows run of `aux-f411`.

## Gate

- `ci:full` on the PR (a new check and a new use of the Arm toolchain);
  add the label once the code steps are pushed.
- `aux-f411` once locally on Windows.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

Hold the shared lock; motor and driver supply off; ask before any run that
drives pins beyond the standing A3 approval.

- **B0. H723 regression** on the refactored platform and USB CDC: flash
  with `bench_fw.py h723`, then `python tools/hil.py run --board h723
  --affected origin/main` (the selector picks the measured fixture suite
  for `stm32/tim`, `stm32/gpio` and `module_adapters`, which also runs the
  bare cases; with the fixture absent its cases defer and get a checklist
  entry), the
  [M7a CDC and startup recovery](../../docs/bench.md#m7a-cdc-and-startup-recovery)
  unplug/replug check and the
  [M7c USB-loss DISARM](../../docs/bench.md#m7c-core-usb-loss-disarm-and-qualification)
  check. Restore the board state it found.
- **B1. F411 skeleton:** put the Black Pill in ROM DFU, `bench_fw.py
  f411`, then: it boots, the CDC console enumerates under its own USB ID
  and prints the first line and a heartbeat every second, the LED blinks,
  unplugging and replugging USB brings the console back; then the `hang`
  bench image resets through the IWDG within its timeout and comes back.
  Reflash the normal image. Record the COM port, UID and DFU serial in the
  inventory.
- One short row per run in the [hardware log](../hardware-log.md); the
  numbers in the PR; the [board state](../hardware-checklist.md#board-state)
  updated (the F411 and its image).

## Exit criteria

- The H723 builds identically to step 0 (or with explained differences)
  and passes B0.
- The F411 skeleton builds in `aux-f411` (CI and Windows), flashes over
  ROM DFU with `bench_fw.py f411`, and passes B1.
- The shared platform, CMake and USB CDC have no family `#ifdef` in shared
  sources; READMEs and docs describe both families; `dup` passes.

## Size and ratings

About 3000 changed lines (vendor sources excluded). D 6, I 8.
