# M7b — H723 NOR, KV, timer adapters and watchdog supervision

Next: done. All steps complete and M7b is in review.

M7b gives M7c's Core what it needs underneath it on the H723: persistent
storage (littlefs KV on the board's external NOR), the STM32 timer adapters
(`TaskTimer`, `PeriodicTask`, `PeriodicTimer`, `OneShotTimer`) and the IWDG
supervisor (D-45). Outputs stay untouched; the board runs bare.

The size estimate is about 4,400 changed lines of code, tests and docs. The
user chose one phase over a split into storage and timing sub-phases.

This plan includes the M7a follow-ups through
[`33c47e8`](https://github.com/drivelinkorg/drivelink_v2/commit/33c47e8).

## Decisions

Planned on 2026-12-12 and revised after review. Design changes are logged as D-107 to
D-113 in [decisions.md](decisions.md).

- **NOR (D-107).** The KV store, and M9's staging later, use the OCTOSPI1
  W25Q64 (`PB2` CLK, `PB6` NCS, `PD11`/`PD12`/`PE2`/`PD13` IO0–3), not the
  SPI1 one, whose CS goes through solder bridge SB3. A first-party
  register driver runs OCTOSPI1 in indirect mode through OCTOSPIM port 1,
  with no HAL and no RTOS dependency, so M9's loader can reuse it. It probes
  the JEDEC ID in 1-1-1 and uses the shared JV/FV volatile two-byte write
  only if needed (see "Facts checked"). Verify QE before reading with
  1-1-4 (6Bh) or using quad page program (32h). Start at HCLK3 240 MHz / 8
  = 30 MHz and raise the clock only after a bench read-back.
  The supported IDs include the JV-DTR in SDR mode and the Puya
  PY25Q64HA listed in WeAct's flash documentation.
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
  reserves `{peripheral: timer, unit: 5, label: system_timer}`. The hwcaps
  checker refuses a reserved unit as `InvalidUnit`, so there is no new wire
  detail. The board hash changes and the board's pin page lists the unit.
- **Watchdog supervision (D-111).** The participants are every
  `PeriodicTask` (deadline max(1 s, 4 periods), realtime or not), the Link
  RX and TX workers (new progress counters the supervisor polls), the USB
  service task, timer-service task and app main task (1 s each for Link,
  USB, timer service and main in steady state). The config task is excluded
  because it erases NOR. Only the supervisor feeds IWDG in the app. On a missed
  deadline it writes the crash record (reason Watchdog, the 16-character
  task name) into handoff v4 with the existing
  `ResetIntent::SupervisorWatchdog`, then stops feeding so IWDG1 resets
  the chip. The loader attributes the name only when the reset cause,
  intent and crash boot sequence agree. Consume the intent during boot
  classification and preserve the existing rules for other crash records.
- **KV init (D-112).** `core_os::nvsInit()` and `NvsInitResult` become
  `kvInit()` and `KvInitResult` in core_os, the native and IDF backends,
  the S3 `main.cpp` and the tests. On H723 only a blank KV region qualifies
  for automatic format (step 5). Return the first mount error and `erased`
  after successful format and remount. Preserve nonblank media on failure.
  The diag code names (`NvsInitFailed`, `NvsWriteFailed`) stay.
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
  (namespace = directory, key = file, publish by atomic rename). It uses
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
  - `clock.cpp` and `clock.hpp` move from TIM6 to TIM5. Adapt
    `ClockDiagnostics` and the app's runtime statistics.
- `vendor/littlefs/`: `v2.11.3` at `6cb4e86540eca0d9ba62500a298385c9d863c8be`, with `lfs.c`, `lfs.h`, `lfs_util.c`, `lfs_util.h` and the
  BSD-3-Clause licence. Add it to `vendor/MANIFEST` and the H723
  `notices/notices.json`. Regenerate `notices/THIRD_PARTY_NOTICES.txt`.
- Native tests: `test_stm32_nor.cpp`, `test_lfs_kv.cpp` with a RAM NOR
  fake, `test_stm32_timer_queue.cpp` and `test_stm32_watchdog.cpp`.

Changed:

- `firmware/components/core_os/include/core_os/kv_store.hpp`, the native and
  IDF backends, `firmware/targets/esp32s3/main/main.cpp` and
  `test_core_os.cpp`: the rename.
- `firmware/components/link/`: `Link::workerProgress()` (RX and TX
  progress counters as relaxed atomics), its README and the Link tests.
- `firmware/platforms/stm32/boot/`:
  - `handoff.hpp` and `handoff.cpp` extend the existing boot-policy v3
    layout to v4 with four `crash_task` words. `boot_policy.hpp` and
    `boot_policy.cpp` record and classify named watchdog resets.
  - a 32-bit variant of `extendedTimerUs`;
  - `LedCode` gains self-test results, a distinct timing failure and the
    grouped reporting sequence described in the gate.
  - `test_stm32_boot.cpp` covers all three.
- `firmware/targets/stm32h723/`:
  - `memory_map.json` gains a `nor` section, with CMake configure checks
    and the generated header;
  - `CMakeLists.txt` adds littlefs, `nor/`, `octospi/` and the new
    sources, and extends `DRIVELINK_H723_BENCH_STARTUP` with
    `selftest` and `starve`;
  - `app/main.cpp` keeps the supervisor and the KV result in
    application-lifetime storage with `AppRuntime`. It starts supervision
    before USB, initializes KV and runs the bench images;
  - `src/usb_cdc.cpp` reports USB progress even when disconnected.
  - `config/target_config.hpp` gains TIM5, the timer and participant
    capacities and the OCTOSPI prescaler;
  - `config/FreeRTOSConfig.h` raises the heap if the new tasks need it;
  - `README.md` is updated.
- `hwcaps/` and `tools/hwcaps/`: the board schema, loader and emitter,
  `Board::reserved_units`, the checker, the WeAct YAML, the generated
  outputs, `docs/boards/`, and tests in `hwcaps/test/` and
  `tools/hwcaps/tests/`.
- `firmware/test/native/CMakeLists.txt` registers the new tests and sources.
- `tools/validation/plans.py`, `tools/validation/checks.py` and
  `tools/tests/validate_tests/` cover image selection and affected inputs.
- `tools/bench_fw.py` (extend `--startup-test` and its existing cache
  guard), `tools/tests/test_bench_fw.py`,
  `docs/bench.md` (M7b steps) and `plans/hardware-checklist.md` (an M7b
  section). Log actual runs in `plans/hardware-log.md`.
- READMEs: the STM32 platform, STM32 core_os, core_os, rtos_util
  (`TaskTimer` on the STM32) and the H723 target.

## Checklist

- [x] **Step 1: facts.** Check against primary sources and record under
  "Facts checked":
  - RM0468: OCTOSPI, OCTOSPIM and the `D1CCIPR.OCTOSPISEL` reset value;
    TIM5 being 32-bit on APB1 and its timer clock;
  - the OCTOSPI pin alternate functions, from the vendored pin data;
  - the W25Q64JV and W25Q64FV datasheets: 9Fh returning `EF 40 17`, 50h
    volatile status-register write enable, QE as SR2 bit 1, the 6Bh dummy
    cycles, 32h, the 20h maximum erase time, the maximum page program time
    and the 05h BUSY bit.
- [x] **Step 2: rename** `nvsInit` to `kvInit`. Windows `native` and
  `fw-s3` passed.
- [x] **Step 3: vendor littlefs** with its `vendor/MANIFEST` and notices
  entries. Windows `gen` passed, and upstream files match byte for byte.
- [x] **Step 4: NOR.**
  - The pure W25Q layer and `NorFlash` are implemented and tested against
    a fake transport. The NOR map configures and builds on Windows.
  - Bound every controller wait and BUSY poll, including after MCU reset
    during a flash operation. Require WEL before each program or erase,
    detect protection and verify writes. Test both variants, QE already set,
    failed QE/status verification, unknown ID, stuck BUSY, controller timeout,
    failed write enable, protected sectors and reset recovery.
  - The OCTOSPI driver. Compare 1-1-1 and quad reads of known mixed data
    in scratch before qualifying quad mode. Keep blank detection independent
    of quad reads. Never touch scratch in the normal image.
  - The NOR map in `memory_map.json`, with configure-time checks
    for alignment, capacity and overlap. Restrict callers to their regions.
    Test page splits, end boundaries, crossing regions, unaligned erases
    and overflowing offsets and lengths before issuing any write.

  Tests: `test_stm32_nor`. Iterate with `fw-h723`.
- [x] **Step 5: littlefs KV.**
  - `LfsKv` with a RAM NOR fake that follows W25Q rules: a program only
    clears bits, and an erase covers 4 KiB.
  - Mount first. Only on `LFS_ERR_CORRUPT` with no underlying error,
    check all 1 MiB for `0xFF` using independent single and quad reads.
    Require matching data and valid ID/status before formatting. Propagate
    probe, timeout, read, mismatch, nonblank corruption and other mount
    errors without any erase/program. Inject each failure and count writes.
    Test blank format, format failure, remount failure and clean reboot.
    Keep `first_err` and report final failure via `err`.
  - Write a reserved temporary file outside user namespaces, check each
    write and close, then rename atomically over the destination. Hide
    temporary files and empty directories from enumeration. Clean orphans
    after a successful mount. Encode names so separators, dot components
    and reserved names cannot alias other keys. Test name limits, invalid
    paths, zero-length and 8 KiB blobs, size queries, undersized buffers
    (no partial copy), missing namespaces and full media.
  - Snapshot all nonempty namespace names before releasing the lock and
    invoking callbacks. Test callbacks that erase namespaces as Core does.
  - The power-cut sweep: interrupt every physical page program and sector
    erase in turn, including partial writes and erases and cuts just after
    completion. Discard RAM state and remount without formatting. Test
    first creation (absent or complete), replacement (old or new), namespace
    deletion (only targeted keys may disappear), enumeration and orphan
    cleanup. Verify unrelated data byte for byte and retry the operation.
  - The STM32 `KvStore` and `kvInit` over the NOR, with a NOR mutex.

  Tests: `test_lfs_kv`. Iterate with `fw-h723`.
- [x] **Step 6: reserved units.** `reserved_units` in hwcaps, TIM5 on the
  WeAct, the checker refusing it as `InvalidUnit`, and the docs. Tests:
  `hwcaps/test/` and `tools/hwcaps/tests/`. Iterate with `gen`, `native`,
  `host-win`, `aux-native`, `fw-s3` and `fw-h723`.
- [x] **Step 7: timers.**
  - Set TIM5 to logical NVIC priority 5. Assert it is numerically at
    least `configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY` and within range.
    Use FromISR notifications and request a yield when needed. Start the
    clock before scheduling but enable RTOS alarm delivery only when ready.
  - Test the 32-bit extension with pending overflow. Handle simultaneous
    UIF and CC1IF without losing either flag or counting an overflow twice.
    Serialize queue changes with the ISR. Compare absolute 64-bit deadlines,
    defer distant alarms until in range and recheck time after arming CC1.
    Pend immediate service for a deadline already passed. Test the arm race,
    cancellation with a pending IRQ and deadlines beyond one full wrap.
  - Preserve DWT cycle-counter availability for fine measurements.
    Replace the TIM6-specific overflow statistics in `AppRuntime` with
    TIM5 overflow and alarm latency measurements. Retire the DWT-based
    missed-wrap estimate. At 480 MHz the 32-bit DWT counter wraps in
    about 9 s, well inside TIM5's roughly 72-minute wrap interval.
    Document the requirement to service the update IRQ within one wrap
    and provide the new diagnostic meanings to M7c.
  - The pure `TimerQueue`: ordering, equal deadlines, periodic re-arm that
    skips missed periods like `skip_unhandled_events`, removal, capacity
    and wrap.
  - The STM32 `TaskTimer` (notified from the interrupt) and the
    timer-service task.
  - `PeriodicTimer`, `OneShotTimer` (cancel waits for a running callback
    unless called on the service task) and `PeriodicTask` (core 0 or no
    affinity). Test coalesced wakes and exact `elapsed_periods`, failed
    `setPeriod()` preserving the old schedule, stop during dispatch,
    self-cancel, stale queued callbacks after restart, capacity exhaustion
    and no callback accessing released context after the fence.

  Tests: `test_stm32_timer_queue` and `test_stm32_boot`. Iterate with
  `fw-h723`.
- [x] **Step 8: watchdog.**
  - The pure supervisor: it feeds only while every participant beats,
    reports the starved index and name, registers and unregisters, starts
    each deadline at registration, and survives counter wrap.
  - Preserve the v1, v2 startup and v3 boot-policy prefixes and the
    256-byte block. Validate version, size and CRC before accessing v4
    fields. Extend the existing upgrade path to zero the new fields
    while keeping DFU requests, startup counters, crash history and
    v3 boot metadata. Include the name in the CRC. Test migration from
    each older version, truncated records, bad CRC, preserved opaque
    future fields and reset during a record write.
  - Use `boot_policy` to publish the name, current `crash_boot_seq`
    and supervisor intent together. On IWDG1 reset preserve the named
    record only when the intent matches and the record is a Watchdog from
    the interrupted boot. Consume the intent before advancing the boot
    sequence. Keep existing fault-record precedence and clear the name
    on anonymous or fault-record writes and crash clearing. Serialize
    handoff updates with app health and DFU writes, and test fault/reset
    interleavings, stale intent and sequence, sequence wrap and a second
    anonymous watchdog. Preserve the existing ROM Go, DFU, NRST and
    three-early-failure tests.
  - `Link::workerProgress()`.
  - The STM32 supervisor task: top priority, every 100 ms, started before
    USB, and the only IWDG feeder.
  - The participants wired in: `PeriodicTask`, the Link RX and TX workers,
    the USB service task, timer-service task and main task. Beat after
    completed work or bounded idle waits. Count RX progress while draining
    frames and TX progress while draining commands or servicing bounded
    backpressure retries. Preserve connection invalidation and TX delivery
    outcomes. Feed USB progress after completed service or bounded restart
    steps in the existing lifecycle. Repeated lock misses alone must not
    appear as healthy USB progress. Wake idle timer service within 100 ms.
    Test backpressure, invalidation during retry, disconnected USB, restart
    and suspend/resume, and a blocked timer callback.
  - Register before relying on a task. Fail startup on required participant
    exhaustion and roll back partial starts. Unregister after stopping and
    reject stale handles on slot reuse. Recompute deadlines with 64-bit
    arithmetic on successful period changes only. Test each transition.
  - Give main a bounded startup deadline derived from NOR worst-case times
    and measured boot work. Document the bound before bench runs. Keep
    supervision active through `kvInit()`. Run long self-tests in a worker
    with bounded progress checks. Test slow success, failed init and a
    stalled boot. Mark startup healthy only after mandatory initialization
    reaches a stable running state. Define and test the storage-error path
    that preserves loader recovery and K1 access. Retain the static
    `AppRuntime` owner and use its existing Link and USB lifetimes.

  Tests: `test_stm32_watchdog`, `test_stm32_boot` and the Link tests.
  Iterate with `fw-h723`, `fw-s3` and `fw-s3-hil-app`.
- [x] **Step 9: bench images and tooling.** Extend
  `DRIVELINK_H723_BENCH_STARTUP` and `bench_fw.py --startup-test`. Add the
  LED codes and the `selftest` and `starve`
  images, and the M7b steps in `docs/bench.md`. Tests: `test_bench_fw` and
  the `LedCode` tests. Build every image with `fw-h723`.
  - Configure `off`, `fault`, `hang`, `selftest` and `starve` explicitly
    in separate build directories. Keep the normal artifact at the existing
    default location and keep the existing explicit `off` configure flag.
    Extend the cache mismatch check and exercise it with the new modes.
    Test switching from every bench mode back to `off`. Install the
    matching M7b loader before the app-only test images so `starve`
    exercises the v4 boot policy. Leave it in ROM DFU after flashing
    the loader to observe first format on verified blank NOR.
  - Include `firmware/components/{core_os,link,rtos_util}` and `protocol/`
    in the H723 affected inputs. Update selection and build-plan tests,
    including the existing protocol exclusion expectation. Run the changed
    checks once locally on Windows.
- [x] **Step 10: close.** Docs and READMEs, and the M7b section of the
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
  - Use a dedicated bench namespace. On each boot verify a mixed scratch
    pattern after erase/program, increment the stored counter exactly once,
    remount and compare. Repeat an LED sequence with separated groups for
    pass/fail, formatted vs mounted, and counter digits (ten pulses for zero).
    Document and test decoding. Log the initial value, then require +1 after
    NRST and +1 after USB power cycling, with no reformat. Expect format
    only on blank media. Never erase existing configuration to force it.
  - A 1 kHz `PeriodicTask` and a 10 ms `PeriodicTimer` run for 10 s with no
    skipped periods. Measure from absolute scheduled deadlines. Require
    10,000 and 1,000 dispatches respectively, each less than one period
    late (1 ms and 10 ms). Include maximum lateness and missed counts in
    the pass decision. Give timing failure a distinct LED code. Append
    the two maximum lateness values in microseconds to the LED sequence
    on demand via a short K1 press. Preserve the long press for DFU.
  - Arm `starve` once using a separate retained test marker before
    withholding a known worker heartbeat. On return skip injection, verify
    IWDG1 reset, valid CRC, Watchdog reason, exact worker name and consumed
    reset intent before showing eight blinks. Override generic watchdog
    LEDs with failure on mismatch. Observe for two IWDG windows without
    another reset. Clear the test marker on normal boot.
  - Reflash the normal image and verify it stays up without a USB host
    for two IWDG windows. Run a CDC time ping, then a reconnect smoke
    check to confirm the supervisor tolerates the recovered USB lifecycle.
    Record the board state. The full M7a qualification remains in M7c.

## Exit criteria

- Every step is ticked, and the power-cut sweep passes.
- Every image builds warning-free. READMEs and docs are current.
- The status handoff carries notes for:
  - **M7c:** report initialization errors from M7b's saved `KvInitResult`
    via `NvsInitFailed` without calling `kvInit()` again. Review output
    handling before watchdog reset separately. Measure littlefs stack
    usage on the config task and run M7a's deferred bench checks.
  - **M9:** reuse `nor/` and `octospi/` in the loader, with slots from the
    NOR map.
  - **M10:** TIM5 is board-reserved and TIM6 is free.
  - **M11:** the SPI1 W25Q64 stays reserved and unused.

## Facts checked

- RM0468 §8, §25 and §26 place OCTOSPI1 and OCTOSPIM on AHB3.
  `RCC_D1CCIPR.OCTOSPISEL=00` selects HCLK3 and is the reset value.
  Use `DCR2.PRESCALER=7` for a divide by eight, yielding 30 MHz with
  the target's 240 MHz HCLK3. In nonmultiplexed mode, OCTOSPIM port 1
  enables CLK, NCS and IO[3:0] and selects source zero for each.
  Use indirect transfers in single-rate SPI mode with DQS disabled.
  Write IR last for commands without an address or AR last for
  addressed commands. Poll FIFO and completion/error flags with a
  deadline. [ST RM0468](https://www.st.com/resource/en/reference_manual/dm00603761.pdf)
- The vendored STM32H72 GPIO modes XML maps port 1 CLK to PB2 AF9,
  NCS to PB6 AF10, IO0 to PD11 AF9, IO1 to PD12 AF9, IO2 to PE2 AF9 and
  IO3 to PD13 AF9. [ST pin data](../../vendor/stm32_open_pin_data/mcu/IP/GPIO-STM32H72_gpio_v1_0_Modes.xml)
- RM0468 lists TIM5 on APB1L with a 32-bit CNT, ARR and CCR1.
  RCC table 53 gives TIM5 a 240 MHz kernel clock with APB1 divided by
  two and the configured HCLK1 at 240 MHz. A prescaler of 239 gives
  1 MHz. [ST RM0468](https://www.st.com/resource/en/reference_manual/dm00603761.pdf)
- The [W25Q64FV Rev S](https://media.digikey.com/pdf/Data%20Sheets/Winbond%20PDFs/W25Q64FV_Rev_S.pdf#page=28)
  uses 01h for SR1 and SR2. The [W25Q64JV Rev K](https://media.digikey.com/pdf/Data%20Sheets/Winbond%20PDFs/W25Q64JV_RevK_3-10-21.pdf#page=27)
  also supports this two-byte form (figure 9c). The shared JEDEC ID cannot
  select a JV-only 31h path. Wait for idle, ensure WEL is clear, read both
  registers and skip the write if QE is set. Otherwise issue 50h then 01h
  with both bytes, changing only SR2 bit 1. Respect volatile refresh timing.
  Read back QE and preserved configuration bits. Fail the probe on mismatch
  before mounting or modifying flash.
- Both variants return `EF 40 17` for the supported 64-Mbit SPI
  parts. `05h` reads SR1 with BUSY in bit 0 and WEL in bit 1.
  The 1-1-4 read `6Bh` uses a 24-bit address and eight dummy clocks.
  Quad page program `32h` uses a 24-bit single-lane address and up
  to 256 bytes of quad data within one page. `20h` erases one aligned
  4 KiB sector. The datasheet maxima are 3 ms for page program and
  400 ms for sector erase. Use these limits to size timeout margins.
  [Winbond FV](https://media.digikey.com/pdf/Data%20Sheets/Winbond%20PDFs/W25Q64FV_Rev_S.pdf)
  [Winbond JV](https://media.digikey.com/pdf/Data%20Sheets/Winbond%20PDFs/W25Q64JV_RevK_3-10-21.pdf)
- The first physical run returned `UnsupportedDevice` with the
  original `EF 40 17` allowlist. WeAct also publishes the Winbond
  JV-DTR and Puya PY25Q64HA datasheets for the board. They specify
  `EF 70 17` and `85 20 17` respectively and document the same SDR
  read, program, erase and volatile status commands. Puya reports EP_FAIL
  in S10 and requires a distinct program/erase completion check. Its volatile
  status refresh does not have the same documented bound as Winbond.
  The EF 70 17 ID is also listed for JV IM/JM ordering options.
  [WeAct flash datasheets](https://github.com/WeActStudio/MiniSTM32H7xx/tree/master/Datasheet/Spi%20Flash)
  [Winbond JV-DTR](https://www.mouser.com/datasheet/2/949/Winbond_Electronics_09072023_W25Q64JV_DTR_RevJ_032-3313372.pdf)
  [Puya PY25Q64HA](https://www.puyasemi.com/download_path/%E6%95%B0%E6%8D%AE%E6%89%8B%E5%86%8C/Flash/PY25Q64HA_Datasheet_V1.7.pdf)
- [littlefs v2.11.3](https://github.com/littlefs-project/littlefs/blob/6cb4e86540eca0d9ba62500a298385c9d863c8be/lfs.c#L2880-L2908)
  commits an empty entry on first creation, hence the rename in step 5.
