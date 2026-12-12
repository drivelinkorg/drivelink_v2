# M7b — H723 NOR, KV, timer adapters and watchdog supervision

Next: step 1, verify the OCTOSPI, TIM5 and W25Q64 facts against primary
sources and record them under "Facts checked".

M7b gives M7c's Core what it needs underneath it on the H723: persistent
storage (littlefs KV on the board's external NOR), the STM32 timer adapters
(`TaskTimer`, `PeriodicTask`, `PeriodicTimer`, `OneShotTimer`) and the IWDG
supervisor (D-45). Outputs stay untouched; the board runs bare.

The size estimate is about 4,400 changed lines of code, tests and docs. The
user chose one phase over a split into storage and timing sub-phases.

## Decisions

Agreed with the user on 2026-12-12. Design changes are logged as D-107 to
D-113 in [decisions.md](decisions.md).

- **NOR (D-107).** The KV store, and M9's staging later, use the OCTOSPI1
  W25Q64 (`PB2` CLK, `PB6` NCS, `PD11`/`PD12`/`PE2`/`PD13` IO0–3), not the
  SPI1 one, whose CS goes through solder bridge SB3. A first-party
  register driver runs OCTOSPI1 in indirect mode through OCTOSPIM port 1,
  with no HAL and no RTOS dependency, so M9's loader can reuse it. It probes
  the JEDEC ID in 1-1-1, sets QE through the volatile status register (50h,
  then 31h), so the flash's non-volatile configuration is never written, and
  then reads with 1-1-4 (6Bh) and programs with quad page program (32h). It
  starts at HCLK3 240 MHz / 8 = 30 MHz and is raised only after a bench
  read-back.
- **NOR map (D-108).** `memory_map.json` holds the map for the app, the
  loader and the bench tools:

  | Region | Offset | Size | Owner |
  |---|---|---|---|
  | Staging slot | `0x000000` | 1 MiB | M9 |
  | Previous-image slot | `0x100000` | 1 MiB | M9 |
  | Boot state records | `0x200000` | 64 KiB | M9 |
  | Reserved | `0x210000` | 4,992 KiB | — |
  | Bench self-test scratch | `0x6F0000` | 64 KiB | M7b bench images |
  | littlefs KV | `0x700000` | 1 MiB (256 × 4 KiB) | M7b |

- **Clock and timers (D-109).** TIM5 (32-bit, APB1) runs free at 1 MHz as
  the monotonic clock; its update interrupt extends it to 64 bits. Its CC1
  is the alarm for a fixed-capacity deadline queue. A `TaskTimer` expiry
  notifies its task from the interrupt. `PeriodicTimer` and `OneShotTimer`
  callbacks run on a high-priority timer-service task with a stop fence,
  like the esp_timer task on the S3. TIM6 is freed.
- **Reserved units (D-110).** Board YAML gains `reserved_units`. The WeAct
  reserves `{peripheral: tim, unit: 5, label: system_timer}`. The hwcaps
  checker refuses a reserved unit as `InvalidUnit`, so there is no new wire
  detail. The board hash changes and the board's pin page lists the unit.
- **Watchdog supervision (D-111).** The participants are every
  `PeriodicTask` (deadline max(1 s, 4 periods), realtime or not), the Link
  RX and TX workers (new progress counters the supervisor polls), the USB
  service task and the app main task. The config task is excluded because
  it erases NOR. The supervisor is the only IWDG feeder. On a missed
  deadline it writes the crash record (reason Watchdog, the 16-character
  task name) into handoff v2 with a "supervisor pending" flag, then stops
  feeding so IWDG1 resets the chip. On `IWDG1RSTF` the loader keeps that
  record, and otherwise writes an anonymous Watchdog record as today.
- **KV init (D-112).** `core_os::nvsInit()` and `NvsInitResult` become
  `kvInit()` and `KvInitResult` in core_os, the native and IDF backends,
  the S3 `main.cpp` and the tests. On the H723 a mount failure formats the
  KV region, remounts and reports `erased` with the first error. A NOR
  probe failure returns an error and formats nothing. The diag code names
  (`NvsInitFailed`, `NvsWriteFailed`) stay.
- **Bench proof (D-113).** Default-off bench images, like M7a's fault and
  hang builds. `selftest` checks the NOR, the KV store and timer lateness
  at boot and shows a pass or fail LED code. `starve` starves one
  supervised task once and must come back showing the 8-blink watchdog
  code. SAVE/REVERT and the crash record over the link stay in M7c's gate.
  M7a's deferred bench checks also stay in M7c.

## Files

New:

- `firmware/platforms/stm32/nor/`: the pure `NorFlash` interface and the
  W25Q64 command layer (JEDEC parse, the volatile-QE sequence, page split at
  256 B, 4 KiB erase alignment, bounded busy polling with a yield hook),
  with a README.
- `firmware/platforms/stm32/octospi/`: the H7 OCTOSPI indirect-mode
  register driver (OCTOSPIM port 1, pin alternate functions from the hwcaps
  pin data, HCLK3 kernel clock), with a README.
- `firmware/components/core_os/backend/littlefs/`: the pure `LfsKv`
  (namespace = directory, key = file, atomic replace on close). It uses
  `LFS_NO_MALLOC` with static buffers: block 4096, read and prog 16, cache
  256, lookahead 32, `block_cycles` 500. It sits over a block-device
  callback set and has a README.
- `firmware/platforms/stm32/core_os/`:
  - `include/core_os/detail/backend_types.hpp`: the STM32 backend states.
  - Pure headers with no CMSIS: `stm32_core_os/timer_queue.hpp` and
    `stm32_core_os/watchdog_supervisor.hpp`.
  - `include/task_timer.hpp` with the S3's `TaskTimer` API, returning `Err`.
  - Sources: `kv_store_stm32.cpp`, `task_timer.cpp`,
    `periodic_task_stm32.cpp`, `periodic_timer_stm32.cpp`,
    `one_shot_stm32.cpp`, `timer_service.cpp`, `watchdog.cpp`.
  - `clock.cpp` moves from TIM6 to TIM5.
- `vendor/littlefs/`: the latest v2 tag at implementation (v2.11.3 when
  planned), with `lfs.c`, `lfs.h`, `lfs_util.c`, `lfs_util.h` and the
  BSD-3-Clause licence. Add it to `vendor/MANIFEST` and the H723
  `notices/notices.json`.
- Native tests: `test_stm32_nor.cpp`, `test_lfs_kv.cpp` with a RAM NOR
  fake, `test_stm32_timer_queue.cpp` and `test_stm32_watchdog.cpp`.

Changed:

- `firmware/components/core_os/include/core_os/kv_store.hpp`, the native and
  IDF backends, `firmware/targets/esp32s3/main/main.cpp` and
  `test_core_os.cpp`: the rename.
- `firmware/components/link/`: `Link::workerProgress()` (RX and TX
  iteration counters as relaxed atomics), its README and the Link tests.
- `firmware/platforms/stm32/boot/`:
  - `handoff.hpp` and `handoff.cpp` move to v2: `crash_task[4]` words, the
    supervisor-pending flag, and the loader's keep-or-overwrite rule;
  - a 32-bit variant of `extendedTimerUs`;
  - `LedCode` gains `SelfTestPass` and `SelfTestFail`;
  - `test_stm32_boot.cpp` covers all three.
- `firmware/targets/stm32h723/`:
  - `memory_map.json` gains a `nor` section, with CMake configure checks
    and the generated header;
  - `CMakeLists.txt` adds littlefs, `nor/`, `octospi/` and the new
    sources, and `DRIVELINK_H723_BENCH_IMAGE` (`off`, `fault`, `hang`,
    `selftest`, `starve`) replaces `DRIVELINK_H723_BENCH_STARTUP`;
  - `app/main.cpp` starts the supervisor before USB, initializes the KV
    store, stops feeding the IWDG directly and runs the bench images;
  - `bootloader/main.cpp` keeps the supervisor's record;
  - `config/target_config.hpp` gains TIM5, the timer and participant
    capacities and the OCTOSPI prescaler;
  - `config/FreeRTOSConfig.h` raises the heap if the new tasks need it;
  - `README.md` is updated.
- `hwcaps/` and `tools/hwcaps/`: the board schema, loader and emitter,
  `Board::reserved_units`, the checker, the WeAct YAML, the generated
  outputs, `docs/boards/`, and tests in `hwcaps/test/` and
  `tools/hwcaps/tests/`.
- `tools/bench_fw.py` (`--bench-image`), `tools/tests/test_bench_fw.py`,
  `docs/bench.md` (M7b steps) and `plans/hardware-checklist.md` (an M7b
  section).
- READMEs: the STM32 platform, STM32 core_os, core_os, rtos_util
  (`TaskTimer` on the STM32) and the H723 target.

## Checklist

- [ ] **Step 1: facts.** Check against primary sources and record under
  "Facts checked":
  - RM0468: OCTOSPI, OCTOSPIM and the `D1CCIPR.OCTOSPISEL` reset value;
    TIM5 being 32-bit on APB1 and its timer clock;
  - the OCTOSPI pin alternate functions, from the vendored pin data;
  - the W25Q64JV and W25Q64FV datasheets: 9Fh returning `EF 40 17`, 50h
    volatile status-register write enable, QE as SR2 bit 1, the 6Bh dummy
    cycles, 32h, the 20h maximum erase time, the maximum page program time
    and the 05h BUSY bit.
- [ ] **Step 2: rename** `nvsInit` to `kvInit`. Tests: `test_core_os`.
  Iterate with `native` and `fw-s3`.
- [ ] **Step 3: vendor littlefs** with its `vendor/MANIFEST` and notices
  entries. Check: `gen` (the vendor check).
- [ ] **Step 4: NOR.**
  - The pure W25Q layer and `NorFlash`, tested against a fake transport.
  - The OCTOSPI driver.
  - The NOR map in `memory_map.json`, with configure-time checks.

  Tests: `test_stm32_nor`. Iterate with `fw-h723`.
- [ ] **Step 5: littlefs KV.**
  - `LfsKv` with a RAM NOR fake that follows W25Q rules: a program only
    clears bits, and an erase covers 4 KiB.
  - Functional tests: name limits, an 8 KiB blob, mount-or-format.
  - The power-cut sweep: cut after the n-th program or erase, for every n
    of a set, erase and list sequence. After each cut, remount: each key
    holds its old or its new value, and no other key changed.
  - The STM32 `KvStore` and `kvInit` over the NOR, with a NOR mutex.

  Tests: `test_lfs_kv`. Iterate with `fw-h723`.
- [ ] **Step 6: reserved units.** `reserved_units` in hwcaps, TIM5 on the
  WeAct, the checker refusing it as `InvalidUnit`, and the docs. Tests:
  `hwcaps/test/` and `tools/hwcaps/tests/`. Iterate with `gen`, `native`,
  `host-win`, `aux-native`, `fw-s3` and `fw-h723`.
- [ ] **Step 7: timers.**
  - The TIM5 clock, with the 32-bit extension helper tested.
  - The pure `TimerQueue`: ordering, equal deadlines, periodic re-arm that
    skips missed periods like `skip_unhandled_events`, removal, capacity
    and wrap.
  - The STM32 `TaskTimer` (notified from the interrupt) and the
    timer-service task.
  - `PeriodicTimer`, `OneShotTimer` (cancel waits for a running callback
    unless called on the service task) and `PeriodicTask` (core 0 or no
    affinity).

  Tests: `test_stm32_timer_queue` and `test_stm32_boot`. Iterate with
  `fw-h723`.
- [ ] **Step 8: watchdog.**
  - The pure supervisor: it feeds only while every participant beats,
    reports the starved index and name, registers and unregisters, starts
    each deadline at registration, and survives counter wrap.
  - Handoff v2 and the loader's keep rule.
  - `Link::workerProgress()`.
  - The STM32 supervisor task: top priority, every 100 ms, started before
    USB, and the only IWDG feeder.
  - The participants wired in: `PeriodicTask`, the Link RX and TX workers,
    the USB service task and the main task.

  Tests: `test_stm32_watchdog`, `test_stm32_boot` and the Link tests.
  Iterate with `fw-h723`, `fw-s3` and `fw-s3-hil-app`.
- [ ] **Step 9: bench images and tooling.** `DRIVELINK_H723_BENCH_IMAGE`,
  `bench_fw.py --bench-image`, the LED codes, the `selftest` and `starve`
  images, and the M7b steps in `docs/bench.md`. Tests: `test_bench_fw` and
  the `LedCode` tests. Build every image with `fw-h723`.
- [ ] **Step 10: close.** Docs and READMEs, and the M7b section of the
  hardware checklist with its pass criteria. Then validation, the bench run
  or its deferral, the status handoff and the PR.

## Gate

- Iterate locally with `gen`, `native`, `fw-h723`, `fw-s3`,
  `fw-s3-hil-app`, `host-win` and `aux-native` at zero warnings, and run
  `quick` before pushing. CI runs the affected jobs. No `ci:full`.
- On the unloaded H723, with outputs untouched (deferred into the
  [hardware checklist](../hardware-checklist.md) if the board or its ports
  are absent):
  - The JEDEC ID reads back and the QE path works on OCTOSPI1.
  - `selftest` passes on first boot (reporting the format), after NRST and
    after a USB power cycle. The KV counter advances by one each boot and
    the scratch pattern reads back.
  - A 1 kHz `PeriodicTask` and a 10 ms `PeriodicTimer` run for 10 s with no
    skipped periods.
  - `starve` resets through IWDG1 and shows the 8-blink code with the record
    retained.
  - Reflash the normal image and record the board state.

## Exit criteria

- Every step is ticked, and the power-cut sweep passes.
- Every image builds warning-free. READMEs and docs are current.
- The status handoff carries notes for:
  - **M7c:** wire `kvInit` and `NvsInitFailed` into the H723 main; consider
    forcing outputs off before the supervisor stops feeding; measure
    littlefs's stack on the config task; run M7a's deferred bench checks.
  - **M9:** reuse `nor/` and `octospi/` in the loader, with slots from the
    NOR map.
  - **M10:** TIM5 is board-reserved and TIM6 is free.
  - **M11:** the SPI1 W25Q64 stays reserved and unused.

## Facts checked

To be filled in by step 1.
