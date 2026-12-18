# Phase 9a — STM32 platform for the F4, and the F411 skeleton

Makes the shared STM32 platform build for the F4 as well as the H7, moves
the H723's USB CDC transport into the shared platform, makes the ROM-DFU
flashing in `bench_fw.py` serve both boards, vendors ST's F4 CMSIS and LL,
and adds the `aux-f411` check with an F411 skeleton image: clocks,
FreeRTOS, the TIM5 µs clock, the IWDG and a USB CDC console heartbeat. No
aux link yet (Phase 9c). Design: [design.md](design.md) §7, §10, §11.
Decisions: D-1 to D-4, D-6 to D-9 in [decisions.md](decisions.md). Agreed
with the user on 2026-12-18.

The board is a WeAct Black Pill F411CEU6 (D-1): 25 MHz HSE, USB-C on
PA11/PA12, LED on PC13, KEY on PA0, BOOT0 and NRST buttons. It is flashed
through the ROM USB DFU with `STM32_Programmer_CLI`, like the H723; there
is no SWD probe on the bench.

## Starting

- The plan commit that opened this phase is on both `aux_controller-phase-9a`
  and `aux_controller-phase-9b` (D-8). The draft PR into `main` holds the
  steps; resume from its first unticked step.
- **9b runs at the same time** on `aux_controller-phase-9b`. This phase
  owns `firmware/platforms/stm32/`, `firmware/targets/stm32h723/`,
  `aux_controller/targets/stm32f411/`, `vendor/`, `tools/bench_fw.py`,
  `tools/version.py` and the new check in `tools/validation/` and
  `.github/workflows/ci.yml`. Don't touch `aux_controller/common/`,
  `aux_controller/runtime/`, `aux_controller/targets/esp32s3/` or
  `firmware/platforms/esp_idf/`. Expect small conflicts with 9b only in
  `docs/bench.md`, `docs/development.md` and `tools/validation/`; whichever
  PR merges second takes `main` in with a merge.
- Read: [workflow.md](workflow.md), the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md)
  (step 7), [firmware/platforms/stm32/README.md](../../firmware/platforms/stm32/README.md)
  and the READMEs of `core_os/`, `gpio/`, `tim/`, `usb/` and
  `module_adapters/`, the [H723 target README](../../firmware/targets/stm32h723/README.md)
  and its `CMakeLists.txt`, `docs/bench.md` (STM32H723 bare-board checks,
  M7a, M7c), `docs/development.md` (checks before a PR, toolchain
  locations, CI), `tools/vendor.py` and `vendor/MANIFEST`, and the
  `CLAUDE.md` files on the path of every file you edit.

## Facts to check

Check these against the F411 datasheet (DS10314), RM0383 and AN2606, and
the WeAct Black Pill schematic, and record what was checked in the PR:

- The clock plan: 25 MHz HSE → PLL → 96 MHz SYSCLK with a 48 MHz USB
  clock; APB1 ≤ 50 MHz (48), APB2 96; the flash wait states at 96 MHz and
  3.3 V; the timer clocks (×2 when the APB prescaler is not 1).
- USB OTG FS on PA11/PA12 (AF10) with no VBUS pin wired on the board: how
  the device runs with VBUS sensing off.
- The ROM USB DFU on the F411: entry (BOOT0 high at reset), the HSE
  frequencies its USB DFU accepts (AN2606), and the DFU serial string
  `STM32_Programmer_CLI -l usb` lists.
- The 96-bit UID address (`0x1FFF7A10`), the flash sector map (4 × 16 KB,
  64 KB, 3 × 128 KB), RAM (128 KB at `0x20000000`).
- TIM5 is 32-bit; TIM1–TIM5 and TIM9–TIM11 exist with the channels and
  bus clocks the unit table gives them.
- Board facts: HSE frequency, LED polarity on PC13, KEY on PA0, BOOT1/PB2
  pull-down.

Already checked in planning (vendored ST open pin data,
`vendor/stm32_open_pin_data/mcu/STM32F411C(C-E)Ux.xml`): USB OTG FS DM/DP
on PA11/PA12; TIM5 CH1–CH4 only on PA0–PA3.

## Part 1 — code

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Moves are `git mv` plus edits, so history
follows the files.

1. **F4 vendor sources.** Add ST's `cmsis_device_f4` and
   `stm32f4xx_hal_driver` (the LL headers and only the LL sources the
   target compiles, such as `stm32f4xx_ll_rcc.c` and
   `stm32f4xx_ll_utils.c`) and the CMSIS device startup/system template
   only if used, with `tools/vendor.py`, pinned in `vendor/MANIFEST` with
   their licences, untouched, plus a notices entry for the F411 image.
   Tests: `tools/vendor.py`'s own check of the manifest hashes.
2. **Family-neutral STM32 platform.**
   - A device-header shim: each target's `config/` provides
     `stm32_device.h`, which includes `stm32h7xx.h` (H723) or
     `stm32f4xx.h` (F411) and the LL headers the platform needs. The
     platform sources that include `stm32h7xx.h` today and that the F411
     builds include the shim instead: `core_os/src/clock.cpp`,
     `core_os/src/timer_service.cpp`, `tim/src/timer.cpp`, and the GPIO
     source. H7-only sources (`cortex_m7/`, `flash/`, `octospi/`,
     `spi_h7/`, `i2c_v2/`, `usart/`, the H723's `core_os` KV, OTA, crash
     report) stay as they are.
   - `gpio/src/gpio_h7.cpp` becomes a common source (the GPIO register
     layout is the same on F4 and H7); only the port clock enable differs
     (`RCC->AHB4ENR` on H7, `RCC->AHB1ENR` on F4), chosen by a small
     per-family file the target names, the way `tim/` names its unit
     table, with no `#ifdef` on the family in shared sources.
   - `tim/src/tim_units_f411.cpp`: the F411's timers (TIM1–TIM5,
     TIM9–TIM11: register base, bus and enable bit, channels, counter
     width, BDTR, encoder support), with the same CMSIS checks as the H7
     table. The `clock.cpp` enable of TIM5 uses the LL bus call valid on
     both families.
   - The IWDG start and feed in `core_os/src/watchdog.cpp` move into a
     shared helper (in `core_os/`) that the H723 supervisor and the F411
     both call; the H723's supervisor logic stays where it is.
   - `module_adapters/` builds for the F4 unchanged; the F411 reserves
     TIM5 (the system clock) as the H723 does.
   - Tests: the TIM driver's register-model tests
     (`firmware/test/native/tests/test_stm32_tim_driver.cpp`) and the GPIO
     tests run on both unit tables / families; a test that the F411 table
     matches the hwcaps `stm32f411ceux` encoder timers.
3. **Shared STM32 CMake.** `firmware/platforms/stm32/cmake/` gains
   functions (one `.cmake` module) for: the CMSIS/LL interface library of a
   family (include paths, the part define, `USE_FULL_LL_DRIVER`,
   `HSE_VALUE`), the FreeRTOS kernel library (ARM_CM4F port, heap_4), the
   `drivelink_rtos_util` library over `core_os` (clock, timer service,
   `TaskTimer`, task platform), the tinyusb CDC device library (dwc2), and
   ELF finalize (bin, hex, map, size). The H723 `CMakeLists.txt` calls
   them and keeps its own memory-map checks, loader/app targets, bench
   modes and stamping. Tests: the H723 builds with zero warnings and its
   loader and app `.bin` are identical before and after the change when
   built from the same commit with the same version (record the
   comparison in the PR; explain any difference).
4. **USB CDC into `firmware/platforms/stm32/usb/`.** Move the H723's
   `UsbCdc` (`targets/stm32h723/src/usb_cdc.{hpp,cpp}`: the
   `drivelink::link::ByteTransport`, lifecycle, restarts, the
   `dcd_event_handler` wrap, the tinyusb callbacks) into the shared `usb/`
   component. The family part (USB power and clock enable, the
   peripheral reset, the D-/D+ pin setup, the IRQ number and handler name,
   VBUS sensing) becomes a small per-family hook the target links: H7 is
   OTG_HS in FS mode with `USB33DEN`; F4 is OTG_FS with VBUS sensing off.
   USB descriptors, `tusb_config.h` and the VID/PID identity stay per
   target. The H723 keeps its behaviour, task priority, stack and stats.
   Tests: the existing `usb/` native tests (`UsbLifecycle`) still pass;
   the H723 builds; behaviour is checked on the bench (B0).
5. **Shared ROM-DFU flashing.** In `tools/bench_fw.py`, make the H723's
   DFU helpers board-parameterised (programmer discovery, `-l usb` listing,
   `parse_dfu_devices`, `select_dfu_device`, the DFU serial from a UID,
   waiting for the device) and add `bench_fw.py f411`: flash the F411 app
   over ROM DFU at `0x08000000` with verify and start, after the user puts
   the board into DFU (hold BOOT0, press NRST); `--port`/`--programmer`
   and `--dry-run` like `h723`. `h723` keeps its options and behaviour.
   Tests: `tools/tests/test_bench_fw.py` (the shared helpers with both
   boards' parameters, the `f411` command lines in dry-run).
6. **F411 skeleton target** `aux_controller/targets/stm32f411/`:
   - `CMakeLists.txt` on the shared CMake (step 3), `CMakePresets.json`,
     `memory_map.json` (one app region at `0x08000000`, 512 KB flash,
     128 KB RAM, main stack size), a linker script generated from it the
     way the H723 does, startup assembly, `config/` (`stm32_device.h`,
     `FreeRTOSConfig.h`, `tusb_config.h`, USB identity).
   - A pure F411 clock plan in `include/` (PLL M/N/P/Q, bus prescalers,
     flash latency, checked at compile time like the H723's
     `H723ClockPlan`) and the code that applies it; native test of the plan
     in the `aux-native` build (the target's pure parts, as the S3 target
     does).
   - `main`: clocks, the TIM5 µs clock and timer service, the IWDG, the
     FreeRTOS scheduler, the shared USB CDC, a console task that writes a
     heartbeat line once a second (uptime, free heap, each task's free
     stack) and blinks the PC13 LED; a fault handler that resets the MCU.
     The heartbeat task feeds the IWDG, so a hung task resets the board.
     No pin other than the LED and USB is touched.
   - The app version (root `VERSION`) and a build id are on the console's
     first line.
   - README (layout, build, flash, console, rules), and the target joins
     `aux_controller/CLAUDE.md`'s target list.
   - Tests: the clock plan's native test; the build (step 7).
7. **The `aux-f411` check.** Use the drivelink-tooling skill.
   `tools/validation/` (`checks.py`, `plans.py`, `ci_affected.py`): the
   check builds the F411 image with zero warnings; its inputs are the
   target, `firmware/platforms/stm32/`, the shared components it builds,
   `vendor/` (F4 CMSIS/LL, FreeRTOS, tinyusb), `protocol/` and `hwcaps/`.
   Its CI step goes into the existing `fw-h723` job (same Arm toolchain);
   rename the job only if the tooling skill says so. `tools/version.py`
   covers the F411 image. Docs: `docs/development.md` (the check, build
   and flash commands, toolchain locations if they change),
   `firmware/platforms/stm32/README.md` (both families, the new parts),
   `docs/bench.md` (an F411 section: putting it in DFU, `bench_fw.py
   f411`, the console's COM port). Tests: the validation tool's tests
   (`tools/tests/validate_tests/`), one local Windows run of `aux-f411`.

## Gate

- `ci:full` on the PR (a new check and a new use of the Arm toolchain).
- `aux-f411` once locally on Windows.
- `dup` passes: the moves remove copies rather than add them; update the
  baseline for removed groups as the
  [code_duplication workflow](../code_duplication/workflow.md) says.
- Before pushing: `python tools/validate.py affected`.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

Hold the shared lock; motor and driver supply off; ask before any run that
drives pins beyond the standing A3 approval.

- **B0. H723 regression** on the refactored platform and USB CDC: flash
  with `bench_fw.py h723`, then `python tools/hil.py run --board h723
  --suite bare` (A3 standing approval conditions), the
  [M7a CDC and startup recovery](../../docs/bench.md#m7a-cdc-and-startup-recovery)
  unplug/replug check and the
  [M7c USB-loss DISARM](../../docs/bench.md#m7c-core-usb-loss-disarm-and-qualification)
  check. Restore the board state it found.
- **B1. F411 skeleton:** put the Black Pill in ROM DFU, `bench_fw.py
  f411`, then: it boots, the CDC console enumerates and prints the
  version line and a heartbeat every second, the LED blinks, unplugging
  and replugging USB brings the console back, and an IWDG reset recovers
  (a stopped heartbeat task, from a bench build or a console command if
  one was built). Record the COM port and serial.
- One short row per run in the [hardware log](../hardware-log.md); the
  numbers in the PR; the [board state](../hardware-checklist.md#board-state)
  updated (the F411 and its image).

## Exit criteria

- The H723 builds identically (or with explained differences) and passes
  B0.
- The F411 skeleton builds in `aux-f411` (CI and Windows), flashes over
  ROM DFU with `bench_fw.py f411`, and passes B1.
- The shared platform, CMake and USB CDC have no family `#ifdef` in shared
  sources; READMEs and docs describe both families.

## Size and ratings

About 3000 changed lines (vendor sources excluded). D 6, I 8.
