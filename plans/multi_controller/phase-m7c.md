# M7c — Core on the H723, USB-loss DISARM, host tools and qualification

Next: done (in review).

M7c finishes M7. The H723 runs the real Core, CoreLink and diag with
pinless types only (no outputs). A USB loss disarms at once (D-36). The host
tools discover, flash and decode the board. The phase also clears the H723
bench checks that M7a and M7b deferred.

The plan was agreed on 2026-12-13 and revised after an independent review.
The review confirmed four blockers on `origin/main` (`7c49ac74`):
- `configMAX_PRIORITIES` is 8 and `PeriodicTask` refuses priority ≥ 7, so the
  factory loops (20 and 10) cannot start;
- the 64 KiB heap is smaller than Core's group slots alone;
- `OtaService::initialize()` latches Error, and with it the ARM gate, on any
  `info()` error;
- CoreLink runs a queued ARM after a USB loss with a fresh ticket.

The SDK also indexes `fixed[kind]`, so appending task kinds needed more than
two enum values. The user kept M7c as one phase. The estimate is about
4,500–5,500 changed lines of code, tests and docs.

## Decisions

Design changes are logged as D-114 to D-122 in [decisions.md](decisions.md).

- **USB loss (D-114).** The loss path closes the Link connection first, then
  disarms with reason Watchdog: no fault latch, and re-arm is allowed. It
  covers bus reset, suspend, unplug, unmount and event-queue overflow.
  Queued command frames keep their connection token, and CoreLink drops a
  frame from a closed connection before dispatch. ARM takes its ticket,
  checks that its connection is still open, then commits. `core.UsbLinkLost`
  is recorded once for each loss that disarmed an armed core. Other losses
  count only in the USB statistics. This refines D-36's diagnostic.
- **Task stats and reset reason in v13 (D-115).** A fixed task is classified
  explicitly. `UsbService` (7) and `Watchdog` (8) are appended. A reply holds
  up to 8 fixed and 8 loop rows, the SDK decoder indexes safely, and the
  fixed task names come from a table per platform. `reset_reason` is a
  portable list in ESP numbering, and the H723 maps `RCC_RSR` into it. No
  version bump: no release has shipped v13 (D-65). Existing v13 decoders
  reject the new rows.
- **App descriptor and crash identity (D-116).** The H723 image carries the
  descriptor in its first 4 KB. The build stamps it before the `.bin.mode`
  hash, which also covers `DRIVELINK_H723_BENCH_CRASH`. Handoff v5 keeps the
  crashed image's ELF SHA-256 with its boot sequence. v4 records report a
  zero SHA, and a record is served as fresh only for the boot after it.
- **Types and layout (D-117).** The H723 registers `actuator.mock`,
  `feedback.mock`, `imu.mock`, `fusion.mock` and `controller.cascade_pid`.
  The WeAct's default layout stays loops-only. This amends D-89.
- **Shared CoreLink and diag (D-118).** `core_link.cpp`, `diag.cpp` and
  `diag_reporter.cpp` move to shared FreeRTOS code. Each platform supplies
  hooks for sizes, clock, reset reason, version, error category, bench crash,
  reboot to loader and CPU load. The S3's behaviour does not change.
- **Priorities and watchdog attribution (D-119).** FreeRTOS gets 32
  priorities, and the loop priority 1..20 maps one to one. Fixed priorities:

  | Task | Priority |
  |---|---|
  | `watchdog` supervisor | 31 |
  | `timer_service` | 30 |
  | `usb_cdc` | 26 |
  | `link_rx`, `link_tx` | 25 |
  | loops | 1..20 (the layout's value) |
  | `core_cfg` | 4 |
  | `diag` | 3 |
  | `h723_main` | 2 |

  `core_cfg` is an unsupervised `PeriodicTask` because it erases NOR. When
  several participants expire together, the supervisor names the first in
  registration order. The bench starve test isolates its target.
- **RAM (D-120).** The FreeRTOS heap grows to about 224 KiB in AXI SRAM, and
  the capture ring takes 64 KiB of AXI SRAM. The limits keep their protocol
  defaults. `after_core_bytes` and `stream_slot_bytes` come from
  measurements, and the RAM estimate refuses layouts that don't fit. The
  H723 README holds the budget table with the measured peak.
- **OTA before M9 (D-121).** The STM32 backend's `info()` succeeds with
  capacity 0 and nothing pending. STATUS reports Idle with capacity 0, which
  the host decoder and `ota.md` accept as "unsupported". BEGIN is refused
  (`InvalidArgument/Unsupported`) without entering Error. ABORT and CONFIRM change nothing.
  ARM stays available.
- **Qualification (D-122).** Conformance gets an H723 expectation map with
  pinless types only, and the S3's stays as it is. The CDC smoke decodes and
  allows status and diag frames while it checks for stale replies. The time
  check is the production `host/test/time_smoke.py`, idle and under traffic,
  with the raw reports kept. Heap free, minimum and largest block are read
  over the link. USB DISARM evidence must be specific to the loss. The
  restoration checks the layout, params, disarmed state and normal build.
- **Bench scope.** The M7c gate, plus every M7a and M7b deferred check the
  single unloaded WeAct allows. Checks that need missing equipment move to
  named phases: other flash variants and blank-device format to M9, fixture
  work to M8.
- **Heap figures on the wire (D-123, asked during step 4, 2026-12-13).** No
  v13 reply carried heap figures, so the user chose to append a 12-byte block
  (free, minimum free, largest free block) to GET_TASK_STATS, in v13 in place
  like D-115, over a new op or dropping the link-read figures. The S3 and
  native report zeros; the SDK returns it with the rows and the CLI prints it
  with `heap-stats`.

## RAM budget (measured on WeAct H723)

| Region | Size | Use |
|---|---|---|
| AXI SRAM | 320 KiB | FreeRTOS heap 224 KiB, capture ring 64 KiB, `.axisram_bss` (USB and Link buffers) the rest |
| DTCM | 128 KiB | `.data`/`.bss`, `AppRuntime`, MSP and interrupt stack |
| SRAM4 | 4 KiB retained | handoff block and backup, crash count words |

Measured FreeRTOS heap (`cli heap-stats`) and stacks (`cli task-stats`):
- Factory loops-only (`control` 1000 Hz, `sensor` 100 Hz): `58,112 B` free/min/largest.
- 3-module saved mock layout (`actuator.mock`, `feedback.mock`, `controller.cascade_pid`): `55,688 B` free/min (`55,656 B` largest) after `SAVE`/reboot; `53,592 B` min across `REVERT`; `57,424 B` steady across USB restart with 1 mock.
- `selftest` peak (with `selftest`, `bench_1khz`, `bench_100hz`, `bench_2khz` + Core): `50,688 B` min free.
- Minimum free stack across factory + 3-mock (all > 1 KiB): `main` 2600, `link_rx` 2744, `link_tx` 2600, `diag` 2276, `timer` 2780, `core_cfg` 4792, `usb_service` 2624, `watchdog` 2704, `core_loop_0` 3776, `core_loop_1` 3828 B.

## Facts checked

- `RCC_RSR` in the vendored `stm32h723xx.h` (`v1.10.8`): `CPURSTF` 17,
  `D1RSTF` 19, `D2RSTF` 20, `BORRSTF` 21, `PINRSTF` 22, `PORRSTF` 23,
  `SFTRSTF` 24, `IWDG1RSTF` 26, `WWDG1RSTF` 28, `LPWRRSTF` 30. The loader
  already captures them in `HandoffBlock::reset_flags`.
- FreeRTOS `configUSE_PORT_OPTIMISED_TASK_SELECTION 1` on the Cortex-M7
  allows at most 32 priorities. The ready lists cost about 20 bytes a level.
- [pid.codes 1209:0010](https://pid.codes/1209/0010/) is pid.codes' Test PID
  for private in-house testing. It must not be used on a device that is
  redistributed, sold or manufactured, as D-105 already records.

## Checklist

- [x] **Step 1: plan and budgets.** This file, D-114 to D-122, the roadmap
  link and status, the facts, the RAM draft and the priority table.
- [x] **Step 2: task stats representation (D-115).** Protocol
  `system_diagnostics.hpp` (explicit fixed-task classification, appended
  kinds, 8 + 8 capacity, platform name tables), the SDK decoder, CLI
  `task-stats`, GUI names, vdev, `firmware/test/uart_comm/protocol.py`,
  `cli-golden.json`, and `docs/protocol/{core,diag}.md` (portable reset
  reasons). Tests: duplicate, malformed and unknown kinds, sparse loop ids,
  a reply at full size. Iterate with `gen`, `native`, `host-win`.
- [x] **Step 3: shared CoreLink and diag (D-118).** Move the three sources to
  `firmware/components/{core,diag}/backend/freertos/`, behind per-platform
  hooks. The S3 keeps its behaviour. Iterate with `native`, `fw-s3`,
  `fw-s3-hil-app`. Run the S3 bare-bench suite if the S3 is attached.
- [x] **Step 4: STM32 backends, OTA and crash identity.**
  - STM32 `core_os`: boot info (crash count in retained SRAM4 words with
    magic and complement, `resetWasCrash`, reboot, version), memory and
    capture, the diag sink, `ota_stm32.cpp` (D-121), system diagnostics
    (cached handles including USB and watchdog, the crash record from the
    handoff, heap figures), and an unsupervised `PeriodicTask` option.
  - `OtaService` and the host decoder learn the unsupported mode; `ota.md`.
  - Handoff v5 with the crash ELF SHA-256 (D-116).
  - Pure helpers in `firmware/platforms/stm32/boot/`: the `RCC_RSR` mapping
    and handoff to `CrashRecord`, fresh or historical.
  - The descriptor placeholder and stamping, with the bench crash flag in
    the build-mode check.

  Tests: `test_stm32_boot` (v4 to v5, identity kept), a new
  `test_stm32_diagnostics`, a native OTA test that ARM still works after a
  refused BEGIN, and the stamping tests in `tools/tests/`.
- [x] **Step 5: connection-aware DISARM (D-114).** Link frames keep their
  token and expose whether a connection is open. CoreLink drops stale frames
  before dispatch. `Core::arm` checks the connection between ticket and
  commit. The USB loss hook closes the connection, disarms and sets the
  pending report. Native tests: a loss before dequeue, during validation,
  just before commit, after commit, and a fast reconnect; a stale CLEAR and
  ACK_FAULT; event-queue overflow. The D-36 rule goes into
  `docs/protocol/core.md` and the core README.
- [x] **Step 6: H723 integration (D-117, D-119, D-120).**
  - FreeRTOS: 32 priorities, the heap and the fixed priorities.
  - `core_config_stm32.cpp` (constexpr base, measured RAM terms) and the
    registered types.
  - `app/main.cpp` extends the existing lifecycle:
    1. diag, then `countBoot`;
    2. `kvInit()` once, reporting its stored result as `NvsInitFailed`;
    3. `loadBoot`;
    4. the USB link with the loss hook registered before Core exists;
    5. `bringUp()`, then `Core::start()`;
    6. CoreLink, which owns the time responder;
    7. the Reporter, then `cacheFixedTaskHandles`;
    8. `commitStartupHealth()` only after all of the above.

    CDC, diag and K1 DFU stay reachable when storage or Core fails.
  - Reboot to loader through the handoff DFU request. The
    `DRIVELINK_H723_BENCH_CRASH` build adds BenchCrash, BenchStall and an
    isolated starve of one loop.
  - The core 0 load from the idle run-time counter.
  - Loops tested across priorities 1..20, saved layouts included.

  Iterate with `fw-h723`.
- [x] **Step 7: host tooling and qualification scripts.**
  - Agent and udev: match `1209:0010` with the "DriveLink" manufacturer,
    the board's product string and the CDC interface, and alias the device
    `h723-<serial tail>`. Tests cover a wrong manufacturer or product, a
    non-CDC interface, a missing serial, duplicate aliases, and an unrelated
    device on the test PID.
  - `bench_fw.py h723 --via-port COMx`: send REBOOT_TO_LOADER, match the CDC
    UID to the ROM DFU serial and refuse any ambiguity, select that DFU
    device, and hold `bench-h723.lock` from reboot through verification.
  - `jtag.py`: decode with the Arm `addr2line`, match the ELF by SHA and
    reject a mismatch.
  - Conformance: the H723 expectation map. `smoke_h723_cdc.py`: decode
    status and diag frames. The timer self-test adds 32 equal deadlines,
    rollover, a cancel during dispatch and a 500 µs period.
- [x] **Step 8: docs, bench and close.** READMEs (H723 target, STM32
  core_os, core, diag, link), the M7c steps in `docs/bench.md`, the M7c
  section of the hardware checklist, validation, the bench, the status
  handoff and the PR.

## Deviations & bench notes

- **Timer self-test scope:** native `test_stm32_timer_service` already covers
  32 equal deadlines, 32-bit TIM5 rollover, and cancel-during-dispatch, so the
  on-device `--startup-test selftest` arms every free TIM5 slot left by Core,
  exercises mutual cancellation during dispatch, and adds `10,000 × 500 µs`.
  On the bench, `selftest` blinked `11 / 1 / 2 / 2` (pass, mounted KV counter
  `22`); the short-K1 timing/JEDEC digit readout was skipped since `11`
  already gates all bounds.
- **Starve target:** `--startup-test starve` passed with `link_rx`. The
  separate isolated loop attribution gate is deferred. See the
  [hardware checklist](../hardware-checklist.md#m7c-h723-core-usb-loss-disarm-and-qualification).
- **Windows CDC reopen race (`smoke_h723_cdc.py`):** `wait_for_reconnect()`
  saw `COM10` in `list_ports` slightly before `usbser.sys` finished exposing
  `\\.\COM10` (`FileNotFoundError(2)`). Added a bounded 5 s `open_cdc` retry
  on reconnect in `firmware/test/uart_comm/smoke_h723_cdc.py` with unit tests
  in `tools/tests/test_smoke_h723_cdc.py`.
- **Windows `pnputil` detach:** `pnputil /disable-device` vetoes with a
  pending-reboot flag if any process holds `COM10` open, so `arm` and
  `pnputil` run back-to-back with no open handle inside `watchdog_ms = 1000`.

## Gate

- Local, at zero warnings: `gen`, `native`, `fw-h723`, `fw-s3`,
  `fw-s3-hil-app`, `host-win`, `agent` (WSL), and `aux-native` if the
  `protocol/` changes reach it; `quick` before pushing. Changed checks and
  tools run once on Windows. CI runs the affected jobs.
- On the unloaded H723, with pinless types only (no pins driven):

  | Check | Pass |
  |---|---|
  | Flash with `bench_fw.py --via-port` | UID enumeration; CLI `info` shows board, MCU, build id and capability hash |
  | Mock layouts and params | apply; SAVE, REVERT and FACTORY_RESET persist across reboots |
  | H723 conformance | pinless types pass by hand |
  | Armed host-side detach (`pnputil`, asking first, D-73) | Disarmed with `UsbLinkLost` and the USB loss counters, unlike a watchdog expiry; no suspend or reset seen: stop and ask |
  | Isolated loop starve (deferred) | one IWDG reset naming the loop, then stable uptime |
  | BenchCrash | fault PC, crash ELF SHA and source line decode with `jtag.py`; decode refuses when there is no matching ELF |
  | Reboot to loader | DFU, reflash through `--via-port` |
  | `time_smoke.py` idle and under traffic | its production criteria pass; a miss stops for the user (D-77) |
  | `GetTaskStats` | more than 1 KiB free on every task |
  | Heap | free, minimum and largest block steady across USB restarts and SAVE/REVERT |
  | CDC | 100 pings and the reconnect smoke |
  | M7a and M7b deferred checks | every one the board allows; the rest move to a named phase |
  | Restoration | normal image, original layout and params, disarmed |

- The S3 bare-bench suite on the shared-code build, or a deferral in the
  checklist.
- Agent discovery is covered by unit tests. The device check on Linux moves
  to M8 unless a Linux host sees the board.

## Exit criteria

- Every step ticked, every image warning-free, READMEs and docs current.
- The status handoff names what M8 (inventory, nightly), M9 (descriptor
  and handoff v5 reuse, OTA backend) and M10 (priorities, RAM headroom) can
  use.
