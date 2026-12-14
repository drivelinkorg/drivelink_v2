# Multi-controller support — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Planning aid](planning.md). Each phase is a PR
into `main` from `multi_controller-phase-<id>`, branched from `main`. The
exception is the M4 sub-phases: they are PRs into the short-lived
`multi_controller-v13` branch, which is promoted into `main` once (D-56).
The `multi_controller` branch carried only the planning PR.

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase, each with its own ratings.

Ratings (1–10) are planning estimates, to choose the agent and model for a
phase. The phase's planning stage re-rates it.
- **Difficulty (D):** how hard it is to get right. It weighs reasoning depth,
  how subtle the failure modes are (concurrency, real time, wire layout,
  power loss), how much is new to the repo, and whether bugs can only be
  found on hardware without a debugger. Mechanical work rates low.
- **Importance (I):** what rides on it. It weighs how many later phases
  build on it, and the cost of a mistake that ships (safety, the wire, a
  bricked board, a rewrite).

| Phase | Scope | D | I | State | PR |
|---|---|---|---|---|---|
| M0 | Plans: decisions, design, roadmap, status, `/multi-phase` skill | 5 | 9 | merged | [#223](https://github.com/drivelinkorg/drivelink_v2/pull/223) |
| M1 | S3 project move and symmetric check names | 5 | 8 | merged | [#225](https://github.com/drivelinkorg/drivelink_v2/pull/225) |
| M2a | Shared FreeRTOS backend, host link and identity | 8 | 9 | merged | [#226](https://github.com/drivelinkorg/drivelink_v2/pull/226) |
| M2b | SPI/I2C, HAL and module backends, logging and build cleanup | 7 | 9 | merged | [#227](https://github.com/drivelinkorg/drivelink_v2/pull/227) |
| M3a | `hwcaps`: core library, checker, `vendor/` tool, MCU generator | 7 | 9 | merged | [#228](https://github.com/drivelinkorg/drivelink_v2/pull/228) |
| M3b | `hwcaps`: board YAML, boards, type needs, S3 switch-over, packaging | 6 | 9 | merged | [#229](https://github.com/drivelinkorg/drivelink_v2/pull/229) |
| M4a | v13: identity, errors, system commands | 7 | 9 | merged | [#232](https://github.com/drivelinkorg/drivelink_v2/pull/232) |
| M4b1 | v13: explicit units, type needs, device checker, S3 pools | 8 | 9 | merged | [#233](https://github.com/drivelinkorg/drivelink_v2/pull/233) |
| M4b2 | v13: aux HELLO and CONFIGURE units, aux link bump | 8 | 9 | merged | [#234](https://github.com/drivelinkorg/drivelink_v2/pull/234) |
| M4c | v13: app descriptor, OTA identity, structured diagnostics | 8 | 9 | merged | [#236](https://github.com/drivelinkorg/drivelink_v2/pull/236) |
| M4 promote | `multi_controller-v13` → `main` | 3 | 8 | merged | [Sync #238](https://github.com/drivelinkorg/drivelink_v2/pull/238), [Promotion #239](https://github.com/drivelinkorg/drivelink_v2/pull/239) |
| M5 | Retire the S3 console | 4 | 5 | merged | [#243](https://github.com/drivelinkorg/drivelink_v2/pull/243) |
| M6 | Arm toolchain, `vendor/`, H723 skeleton, `fw-h723` | 8 | 9 | merged | [#235](https://github.com/drivelinkorg/drivelink_v2/pull/235) |
| M7 | H723 core bring-up (USB CDC, KV, watchdog, crash record) | 9 | 10 | merged | |
| M7a | STM32 runtime, loader recovery, CDC and shared Link | 9 | 10 | merged | [#244](https://github.com/drivelinkorg/drivelink_v2/pull/244), [#245](https://github.com/drivelinkorg/drivelink_v2/pull/245), [#246](https://github.com/drivelinkorg/drivelink_v2/pull/246) |
| M7b | NOR, KV, timer adapters and watchdog supervision ([plan](phase-m7b.md)) | 8 | 10 | merged | [#247](https://github.com/drivelinkorg/drivelink_v2/pull/247) |
| M7c | Core, mock layout, USB-loss DISARM, host tools and qualification ([plan](phase-m7c.md)) | 9 | 10 | merged | [#248](https://github.com/drivelinkorg/drivelink_v2/pull/248) |
| M8 | Bench and HIL with two main boards ([plan](phase-m8.md)) | 7 | 8 | merged | [#260](https://github.com/drivelinkorg/drivelink_v2/pull/260) |
| M9 | H723 bootloader and OTA | 8 | 8 | planned | |
| M10 | STM32 TIM drivers and types on the H723 | 7 | 9 | planned | |
| M11 | H723 buses | 7 | 7 | planned | |
| M12 | Host allocation solver and `config plan` ([plan](phase-m12a.md)) | 9 | 9 | merged | [#249](https://github.com/drivelinkorg/drivelink_v2/pull/249), [#250](https://github.com/drivelinkorg/drivelink_v2/pull/250), [#251](https://github.com/drivelinkorg/drivelink_v2/pull/251) |
| M12a | Planning metadata and SDK model ([checklist](phase-m12a.md)) | 7 | 9 | merged | [#249](https://github.com/drivelinkorg/drivelink_v2/pull/249) |
| M12b | Hybrid allocation solver and diagnostics ([checklist](phase-m12b.md)) | 9 | 9 | merged | [#250](https://github.com/drivelinkorg/drivelink_v2/pull/250) |
| M12c | `config plan`, configuration integration and guide ([checklist](phase-m12c.md)) | 7 | 8 | merged | [#251](https://github.com/drivelinkorg/drivelink_v2/pull/251) |
| M13 | GUI pin pickers and auto-assign | 5 | 5 | planned | |
| M14 | H723 UART host link | 4 | 4 | planned | |

Why the highest ratings:
- **M12a and M12b (I 9).** The CLI and M13 share the verified allocation
  metadata and solver. M12b (D 9) must handle coupled timers and pins,
  preserve existing wiring and distinguish proven conflicts from search limits.
- **M7 (9, 10):** the first real firmware on the H723 with no debugger:
  TinyUSB, the RTOS, littlefs, the watchdog and the detach-DISARM rule at
  once. Every later H723 phase builds on it.
- **M2, M4b1 (8, 9):** behaviour-neutral refactors of the link layer and
  `core_os` under real-time rules (M2), and changing how every layout claims
  hardware (M4b1). Subtle regressions are easy to miss.
- **M6, M9 (8):** bare-metal startup, linker, clocks, caches and the loader
  without a probe (M6); power-safe install and rollback (M9). A mistake can
  leave the board needing the BOOT0 key.
- **M3, M10 (I 9):** `hwcaps` is the data every checker and solver reads;
  M10 carries the reworded force rule (D-67), a safety rule.
- **M5, M14 (4):** mostly removal (M5) or a second transport on an existing
  seam (M14).

## Decisions

Every decision is logged with its id in [decisions.md](decisions.md) (D-0a
to D-138, 2026-12-14). D-65 to D-77 settle an independent review's open
points. The most consequential:

- **No release from `main` until this line is done; correctness and
  minimal rewrites come first** (D-65). No v12 layout migration (D-69).

- **Three layers** (platform, target, board), with the S3 project moved to
  `firmware/targets/esp32s3/` and one STM32 platform shared with the F411
  aux (D-4 to D-7).
- **`hwcaps`**, a new shared library of MCU tables (generated from ST's
  open pin data), board YAML and a checker. The host ships it (D-17, D-21,
  D-26, D-27, D-40, D-41).
- **Explicit pins and units on the device**, which only checks; a host
  solver and `config plan` fill in "auto" (D-19, D-20, D-22 to D-24).
- **Types self-described, hardware identified** by board id and table hash
  (D-29).
- **One bump per protocol** on a short-lived branch: core 13, diag 4,
  agent 4, the aux link's next version (D-15, D-56, D-66).
- **STM32 timers are shared**, with an interrupt-masked force and a
  reworded force-register rule (D-67).
- **USB CDC first, a new safety rule that a USB detach DISARMs, no text
  console on either MCU** (D-2, D-36, D-38).
- **H723 updates:** our own install-and-rollback bootloader, staging and
  littlefs on external NOR, ROM DFU recovery through a reboot-to-loader
  command, a minimal loader from M6, STM32CubeProgrammer for DFU (D-14,
  D-37, D-42, D-43, D-71, D-72).

## Handoffs

One short note per finished phase or sub-phase: what later phases can now
use (with links to the READMEs), known limits, and deviations from the
design.

**M0 (plans).** The design, the roadmap, this status file, the decision log
and the `/multi-phase` skill. An independent review checked them against
the code; its fixes are in, and its open points are D-65 to D-77. Nothing
to build on yet.

**M1 (S3 project).** The IDF project is in `firmware/targets/esp32s3/`.
Shared components and the standalone UART HIL app stay under `firmware/`.
Use `fw-s3`, `fw-s3-hil-app` and `fw-s3-package`, with `fw-nolog` through M5.
The private nightly keeps using `tools/hil.py` at the tested commit (D-78).
The bare suite passed with restoration verified. The explicit-image OTA
check is in M4c's gate. See the [firmware README](../../firmware/README.md),
[development guide](../../docs/development.md) and [hardware log](../hardware-log.md).

**M2a (FreeRTOS and host link).** The S3 uses shared FreeRTOS tasks and
synchronization, an ESP-IDF clock and task hook, and a link that owns both
workers above its UART byte transport. CoreLink and the diagnostic reporter
use that link with fixed frame queues. `core_os::deviceIdentity()` supplies
the S3 MAC and application build identity for v12 GET_INFO. See
[core_os](../../firmware/components/core_os/README.md),
[link](../../firmware/components/link/README.md) and
[ESP-IDF UART](../../firmware/platforms/esp_idf/uart_comm/README.md).
CoreLink still has S3 build config, CPU load and bench crash glue.
M2b owns the bus and HAL moves and remaining header and CMake work.
Both S3 campaigns passed with the board restored. See the
[hardware log](../hardware-log.md).

**M2b (platform drivers).** The auxiliary bus and BNO055 use the same
[I2C master](../../firmware/components/bus_master/README.md). SPI has a
separate master interface for DMA and chip-select timing. The main image
links [ESP-IDF module adapters](../../firmware/platforms/esp_idf/module_adapters_idf/README.md),
and both S3 projects use the relocated HAL components. Shared module builds
use the same source lists. M3 still owns the S3 GPIO allowlist replacement,
M4 the portable error category on the wire, and M11 the STM32 bus backends.
All Windows gates and both S3 bench campaigns passed at `bc05c43`. See the
[checklist](phase-m2b.md) and [hardware log](../hardware-log.md).

**M3a (`hwcaps` core, `vendor/`, MCU generator).** Adds the pure C++20
`drivelink::hwcaps` static library (`hwcaps/`), the registry (`McuKind`,
`BoardId`, `LinkTransport`), the bounded allocation-free resource checker
(`checkInstance()`, `checkLayout()`, `isValidUartLink()`), the `vendor/`
manifest and fetch-and-verify tool (`tools/vendor.py`, pinned
`stm32_open_pin_data` BSD-3-Clause for `STM32H723VGT6` and `STM32F411CEU6`),
and the MCU table generator (`tools/hwcaps/gen.py`, plus hand-written
`esp32s3` spec). `hwcaps/test/` runs inside `native` and `gen` checks
`vendor.py --check` and `tools/hwcaps/gen.py --check`. See the
[hwcaps README](../../hwcaps/README.md) and [vendor README](../../vendor/README.md).
Known limits: board YAML + generator, the four board definitions,
`protocol/defs/` type-need annotations, S3 `gpio_policy`/IMU switch-over,
notices updates, `aux-native` linking, and ROS/Debian packaging belong to M3b.
Deviation from design: enum string helpers are named `nameOf(...)` rather than
`toString(...)` to avoid doctest ADL collisions, and `STM32H723VGTx`
`_C`-suffixed pins (`PC2_C`, `PC3_C`) normalize to `PC2`/`PC3`.

**M3b (`hwcaps` boards, type needs, S3 switch-over, packaging).** Board YAML
in `hwcaps/defs/boards/` for the S3 devkit, the two aux devkits and the WeAct
MiniSTM32H723, generated into `hwcaps/boards/`, `gen/boards.hpp`
(`kAllBoards`, `findBoard()`) and the pin tables in
[docs/boards/](../../docs/boards/README.md). `Board` gained the LED polarity
and the external flash. `protocol/defs/` gpio params carry a pin `function`
(and `group`, and a `frequency` param per type), emitted into
`hwcaps/include/drivelink/hwcaps/gen/type_needs.hpp` (`findTypeNeeds()`); they
enter the descriptor hash (now `0x0EC34DF7`) and stay off the wire. The S3
core checks pins on `CoreConfig::board` (`isModulePinAllowed`,
`isLinkPinAllowed`, a 256-bit `PinSet` of link pins) and `gpio_policy.hpp`
is gone; the BNO055 bus checks its pins and port on the board. `libdrivelink`
links `drivelink::hwcaps` PUBLIC, `aux-native` builds it strictly, and the
`drivelink_hwcaps` ROS package and the STM32_open_pin_data notices ship. See
the [hwcaps README](../../hwcaps/README.md), the
[definitions keys](../../docs/protocol/definitions.md) and the
[checklist](phase-m3b.md). Known limits: only `kReserved` and `kLinkOnly`
refuse pins; `kStrap`, `kUnsafeAtReset`, functions, units and frequencies are
not checked on the device yet (M4b1). Deviations: the board YAML lives in
`hwcaps/defs/boards/` (beside `defs/mcus/`), the type pages show a "Pin
needs" table rather than a column, and the bench inventory reads the
generated `docs/boards/esp32s3_devkit.md` table.

**M4a (identity, errors and system commands).** Core v13 GET_INFO reports
length-prefixed identity and the board's MCU, core count, capability hash
and transport. Describe and its hash follow the running registry. USB CDC
boards reject UART changes and leave the factory UART pins available to
modules. Vdev can select a board with `--board`. Diagnostic and agent wire
versions are both 4. The S3 ROM loader answered on COM3 after the new system
command, and both S3 HIL campaigns restored the saved configuration.
M4c applies the shared error categories to OTA. See the
[core](../../docs/protocol/core.md), [diagnostic](../../docs/protocol/diag.md)
and [agent](../../docs/protocol/agent.md) contracts and the
[phase checklist](phase-m4a.md).

**M4b1 (explicit units, type needs, device checker, S3 pools).** Peripheral
types name their units in `unit` params (`ItemFlag::HwUnit` 0x0200, `0xFF`
none), and the S3 servo names its `ledc_timer`. Each type's `TypeDesc`
carries its pin needs (`pin_needs`, `frequency_param_id`; D-96), which
`hwcaps::claimsFor` turns into checker claims. Layout validation runs the
incremental `hwcaps::LayoutChecker` in a workspace that core allocates at
setup, with explicit units required, unsafe-at-reset outputs refused and a
detail for each refusal (64–73, D-91). The S3 pools take only the units they
are given and refuse a taken or missing one. Every main board's YAML carries
its `default_layout`, which the boot builds (the WeAct's has its two loops on
core 0). The host writes unit params like pins (`null` = none) and clears an
entry whose unit moves. Known limits: the GUI shows unit numbers, not
peripheral names (M13); the host has no pin needs, so `unit: auto` waits for
M12. On the S3 the bare-bench suite (27 cases, including the explicit-unit
pool checks) and the UART campaign (22) passed, six MCPWM units ran at six
PWM frequencies, and with a 13-module layout saved `main` kept 2072 B and
`core_cfg` 2460 B of stack free; the aux pair check moves to M4b2. See the [core contract](../../docs/protocol/core.md#pins-and-units),
the [definitions](../../docs/protocol/definitions.md), the
[hwcaps README](../../hwcaps/README.md) and the
[phase checklist](phase-m4b1.md).

**M4b2 (aux link v3 and explicit units).** Both peers exchange the
generated board ID and CRC-32 in HELLO and require explicit units in
CONFIGURE. The main and aux validate with `hwcaps`; the main scopes each
claim to the node that owns it. An unverified identity allows empty
diagnostic exchanges. Attached channels stay unavailable, with ARM
blocked. Both S3 aux variants built, and the main passed bare-bench, UART
and ROM loader checks. The disarmed two-devkit smoke moves to M4 promote
because COM5 was absent. See the [wire contract](../../docs/protocol/aux-link.md),
[aux common README](../../aux_controller/common/README.md) and
[phase checklist](phase-m4b2.md).

**M4c (app descriptor, OTA and structured diagnostics).** The S3 image carries
the shared app descriptor and the SDK verifies the live board, uploaded ELF
and capability hash. `GetTaskStats` and `GetCrashRecord` serve the A3 checks
and crash decoding over the link. The S3 keeps a bounded fault record in
retained RAM. `UsbLinkLost` is reserved for M7. See the [OTA contract](../../docs/protocol/ota.md),
[core protocol](../../docs/protocol/core.md#system-family-1), and [phase checklist](phase-m4c.md).

**M4 promotion.** PR #239 combines the v13 line and the M6 H723 work.
Its full CI gate precedes M5, M7 and M12. The M4b2 devkit-pair smoke remains
deferred to M8. A follow-up PR into `multi_controller-v13` (`fix_m4_review_findings`)
fixes PR #239's independent-review findings: aux unit staging, unchanged-pin
re-apply after table updates, holding back OTA auto-confirm when
`layout_invalid` becomes set, caching task handles for `GetTaskStats`, streaming
OTA app-descriptor checks with a 512 B scratch buffer, variable-length hex alias
refusal, per-unit SPI CS limits (`SpiCs`), and the `validateLayout` comment. See the [promotion checklist](phase-m4-promote.md),
[M4b2 hardware checklist](../hardware-checklist.md#m4b2-aux-link-v3-on-the-devkit-pair), and
[M4 review fixes bare-board checks](../hardware-checklist.md#m4-review-fixes-bare-board-checks).

**M5 (retire the S3 console).** Retired `diag.stack_log_s` (`0x0022`) from
`protocol/defs/system.yaml`, core/diag, docs, and `cli-golden.json`; silenced
the S3 console (`CONFIG_ESP_CONSOLE_NONE=y`, `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`,
`CONFIG_LOG_DEFAULT_LEVEL_NONE=y`, `CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y`) and
stripped `ESP_LOGx`, `LINK_LOG*`, `DIAG_CONSOLE_LOG`, `sdkconfig.ci.nolog`,
`diag_log.hpp`, `bench_affinity.hpp`, and `esp_log.h` in favor of text-free
4-arg `DIAG_ERROR`/`DIAG_WARN`. Kept `esp_driver_usb_serial_jtag` in
`firmware/targets/esp32s3/CMakeLists.txt` (`CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y`,
with `esp_vfs_console` and `vfs` excluded) because omitting it causes IDF's
`esp_system/clk.c` to power off USB-Serial-JTAG on boot and break built-in JTAG.
Retired `fw-nolog`, `fw monitor`, `MainBoard.console`, the main `console` tag/fixture,
and switched `aux_hil_bench.py` main stacks to `cli task-stats` (keeping COM5
`aux_console`). Verified `bare-bench` (`26` pass, `1` pass-after-rerun, `1`
deferred explicit-image OTA; min free stack `1608 B`) and `jtag.py info` on the
S3 (`24f42cb`). See [phase-m5.md](phase-m5.md), [firmware/CLAUDE.md](../../firmware/CLAUDE.md),
and [hardware-log.md](../hardware-log.md).

**M6 (Arm toolchain, `vendor/`, H723 skeleton, minimal loader, `fw-h723`).**
Pins Arm GNU Toolchain `14.3.rel1` (`tools/setup_windows.py arm`, `tools/setup_linux.sh arm`),
vendors `cmsis-core` `v5.9.0_20250520` (`fix_620`), `cmsis-device-h7` `v1.10.8`,
`stm32h7xx-hal-driver` LL `v1.11.7`, and `FreeRTOS-Kernel` `V11.3.3` (`ARM_CM4F`),
adds `firmware/platforms/stm32/` (`boot/` pure helpers + `test_stm32_boot` native tests,
and `cortex_m7/` table-driven 16-region deny-background MPU, caches, ECC flush, fault trampolines, ROM jump),
single-source `firmware/targets/stm32h723/memory_map.json`, sector-0 loader + FreeRTOS/IWDG
minimal app, `tools/bench_fw.py h723` (separate `bench-h723.lock`), `docs/adding-a-target.md`,
and the warning-free `fw-h723` check and `amd64`-only `image-arm` CI job. All 7 bare-board
WeAct MiniSTM32H723 checks passed (`88f6e0d`). See the
[STM32 platform README](../../firmware/platforms/stm32/README.md),
[H723 target README](../../firmware/targets/stm32h723/README.md),
[checklist](phase-m6.md), and [hardware log](../hardware-log.md).
Known limits: TinyUSB, littlefs, and HAL `.c` drivers are deferred to M7 (P15–16);
`UID_BASE` (`0x1FF1E800`) is blocked by MPU Region 0 until M7 adds an RO region;
`PLL1Q` (`48 MHz`) caps `SPI1` NOR at `24 MHz` until M7/M9/M11 move USB or SPI1 to `PLL3`.

**M7a (H723 runtime and CDC).** The loader starts IWDG before app launch and
holds after three early failures with the retained record. The app boots
without USB enumeration, uses TIM6 for monotonic time, and answers the
production time ping over full-speed TinyUSB CDC. The UID serial and
development VID/PID are in the [H723 README](../../firmware/targets/stm32h723/README.md).
The [shared Link](../../firmware/components/link/README.md) carries USB
connection tokens through its queues and handles bounded TX backpressure.
The follow-ups moved app ownership into static `AppRuntime`, added the
USB restart lifecycle and diagnostics, and introduced handoff v3 with
boot sequence and reset intent. M7b adds storage, the remaining timer
adapters and watchdog supervision, including named crash records in
handoff v4. M7c must consume the USB loss
signal for D-36, run structured diagnostics and qualify timing with the
full core. The [hardware checklist](../hardware-checklist.md#m7a-h723-usb-cdc-and-recovery)
tracks bench cases deferred for unavailable ports. See the
[M7a checklist](phase-m7a.md).

**M7b (NOR, KV, timer adapters and watchdog supervision).** Adds the
OCTOSPI1 indirect-mode driver (`30 MHz` on `HCLK3 / 8`) and W25Q64 command
layer supporting Winbond FV/JV (`EF 40 17`), JV-DTR SDR (`EF 70 17`), and
Puya PY25Q64HA (`85 20 17`), the NOR partition map in `memory_map.json`,
vendored `littlefs v2.11.3` with the `LfsKv` atomic-rename KV backend
(auto-formatting only verified blank media), `core_os::kvInit()` / `KvStore`,
the 1 MHz TIM5 monotonic clock and alarm queue (`TaskTimer`, `PeriodicTask`,
`PeriodicTimer`, `OneShotTimer`, `timer_service`), `Link::workerProgress()`,
the top-priority IWDG `WatchdogSupervisor`, handoff v4 named watchdog crash
records, and `Board::reserved_units` in `hwcaps` (WeAct reserves TIM5,
freeing TIM6). See [STM32 NOR](../../firmware/platforms/stm32/nor/README.md),
[STM32 OCTOSPI](../../firmware/platforms/stm32/octospi/README.md),
[littlefs KV](../../firmware/components/core_os/backend/littlefs/README.md),
[STM32 core_os](../../firmware/platforms/stm32/core_os/README.md),
[shared Link](../../firmware/components/link/README.md),
[H723 target README](../../firmware/targets/stm32h723/README.md), and the
[M7b checklist](phase-m7b.md). Bench verification on the unloaded WeAct
MiniSTM32H723 passed NOR/KV persistence across NRST and USB power cycles,
10,000 × 1 kHz (`10 µs` max lateness) and 1,000 × 100 Hz (`4 µs` max
lateness) zero-missed timing, `starve` single IWDG reset to 8-blink
`link_rx` attribution, and restored normal-app unconnected USB startup plus
CDC 100-ping (`median 137.0 µs`, `p95 213 µs`, `max 312 µs`) and
partial-frame reconnect smoke (`recovery_s 17.332` on `COM10`); see
[hardware-log.md](../hardware-log.md). Known limits: task stack high-water
marks without SWD stay deferred to M7c in the
[M7b hardware checklist](../hardware-checklist.md#m7b-h723-nor-timers-and-watchdog),
alongside M7a's deferred bench checks. Deviation from initial plan: expanded
the W25Q64 JEDEC allowlist with the WeAct-documented Winbond JV-DTR and Puya
PY25Q64HA IDs after the first physical probe returned `UnsupportedDevice`.

The PR review follow-up adds a retained backup, terminal watchdog expiry
with a TIM5 liveness check, callback cancellation fences, and read-only KV
mount and recovery. Original bench observations apply to the prior images.
See the updated hardware checklist for review-fix image qualification and
consecutive counter and JEDEC observations.

**M7c (Core, mock layout, USB-loss DISARM, host tools and qualification).**
The H723 runs the real Core, CoreLink and diag with the pinless types (the
four mocks and `controller.cascade_pid`, D-117); the factory layout stays
loops-only. Later phases can use:
- shared FreeRTOS CoreLink and diag behind platform hooks (D-118):
  [core README](../../firmware/components/core/README.md),
  [diag README](../../firmware/components/diag/README.md);
- connection-bound commands and the USB loss DISARM (D-114):
  `ConnectionGuard`, `Link::connectionOpen`, `ByteTransport::isOpen`, and
  the lock-free `Core::disarm` that reports whether it disarmed
  ([link README](../../firmware/components/link/README.md),
  [core.md](../../docs/protocol/core.md));
- explicit task kinds with 8 fixed and 8 loop rows, and the heap block on
  GET_TASK_STATS (D-115, D-123; CLI `task-stats`, `heap-stats`);
- the OTA-unsupported mode, capacity 0 with BEGIN refused and ARM kept
  (D-121, [ota.md](../../docs/protocol/ota.md)), until M9 gives the H723 slots;
- handoff v5 with the crashed image's ELF SHA, the stamped app descriptor
  and crash decoding through `jtag.py decode` with the Arm addr2line (D-116);
- 32 FreeRTOS priorities with loops 1..20 one to one (D-119,
  `stm32_core_os/priorities.hpp`), a 224 KiB heap and a 64 KiB capture ring
  (D-120): [STM32 core_os README](../../firmware/platforms/stm32/core_os/README.md),
  [H723 README](../../firmware/targets/stm32h723/README.md);
- host tooling: agent discovery of the H723 (`h723-` aliases, udev rule),
  `bench_fw.py h723 --via-port`, `host/test/hil/h723_conformance.py`, and a
  CDC smoke that accepts status and diag frames.

Bench verification passed on 2026-12-13 on both the unloaded WeAct
MiniSTM32H723 (`COM10`, UID `13003B000251353036343835`) and the main ESP32-S3
(`COM3`, `bare-bench`: `27` pass, `0` reruns, `1` deferred explicit-image OTA,
min free stack `1552 B` on `diag`):
- `--via-port COM10` reflash confirmed live UID -> DFU SN (`357334493035`)
  mapping; `ota-status` reported `Idle` / `capacity 0` (D-121);
- `task-stats` min free stack `2276 B` (`diag`; `watchdog 2704 B`, `timer
  2780 B`, `core_cfg 4792 B`, `core_loop_0/1` `3776/3828 B`); `heap-stats`
  `58,112 B` baseline/restored, `55,688 B` with 3 saved mocks (`53,592 B`
  min across REVERT), `57,424 B` steady across USB restart, `50,688 B` min
  during `selftest`;
- 3-mock pipeline `SAVE`/reboot/`REVERT`/`FACTORY_RESET` and
  `h723_conformance.py` (`5` pinless types, `12` absent) passed;
- armed `pnputil` USB detach (`watchdog_ms 1000`, `arm 245 ms`, `disable
  315 ms`) disarmed with `last_disarm_reason 2` (`Watchdog`), one
  `core.UsbLinkLost` (`code 264`), `0` `WatchdogTimeout`, continuous
  `uptime_us`, re-arm OK;
- `time_smoke.py` idle (`rtt_p95_us 309.0`, `residual_p95_us 55.15`,
  `prediction_change_p95_us 11.20`) and `--traffic` (`rtt_p95_us 279.0`,
  `residual_p95_us 47.31`, `0` overruns, `longest_tick_us 53`), CDC
  100-ping (`median 190.0 µs`, `p95 332 µs`, `max 869 µs`) and
  `--reconnect --leave-partial` (`recovery_s 37.402`, `post` median `172.0 µs`,
  `p95 254 µs`, `max 864 µs`) passed;
- `--startup-test crash` (`BenchCrash`) decoded with `jtag.py decode` to
  `core::platform::benchCrash()` (`platform_hooks.cpp:87`) and refused a
  missing ELF (exit `2`); `--startup-test starve` logged one IWDG reset to
  `link_rx`. Isolated Core-loop attribution remains deferred. The
  `--startup-test selftest` image blinked `11 / 1 / 2 / 2` (pass, mounted
  KV counter `22`). See [hardware-log.md](../hardware-log.md) and
  [hardware-checklist.md](../hardware-checklist.md#m7c-h723-core-usb-loss-disarm-and-qualification).

For later phases:
- **M8:** `h723_conformance.py`, `bench_fw.py h723 --via-port`, and the agent
  `h723-*` discovery / udev rule (Linux USB device test deferred to M8) are
  ready for two-board inventory and nightly HIL integration.
- **M9:** reuse `src/app_descriptor.cpp`, `tools/stamp_h723_descriptor.py`,
  handoff v5 crash SHA tracking, and replace `ota_stm32.cpp`'s capacity-0
  stub with NOR slots; second flash variant and blank-NOR first format checks
  remain in M9.
- **M10:** 32 FreeRTOS priorities (`loops 1..20` one-to-one) and ~58 KiB
  factory / ~55 KiB 3-mock heap headroom and >= 2,276 B free task stacks are
  in place for STM32 TIM drivers and pin-bearing types.

Known limits: the H723 registers no pin types until M10; the OTA slots come
in M9; the ROM DFU serial derivation `bench_fw.py` uses is confirmed live
on `COM10` (`357334493035`). Deviations from the plan: the native
timer-service tests already covered 32 equal deadlines, TIM5 rollover and
cancel during dispatch, so the on-device self-test arms every slot Core leaves
free, cancels mutually during dispatch and adds the 500 µs timer; the starve
image still targets `link_rx`, which stays a single deterministic participant
now that Core's loops are supervised too; `smoke_h723_cdc.py` gained a 5 s
reopen retry after `wait_for_reconnect()` to avoid a Windows `usbser.sys`
`FileNotFoundError(2)` race (`test_smoke_h723_cdc.py`). See the
[M7c checklist](phase-m7c.md).

**M8 (two-board bench and HIL).** `tools/hil.py` selects the S3 by default
or an explicit main-board inventory entry. The H723 uses its own lock and
recovery record, UID-matched app-only DFU, and the pinless HIL suite. The
[private nightly companion](https://github.com/drivelinkorg/drivelink-hil-ops/pull/2)
reports both board outcomes at the same SHA. The H723 passed bare HIL and
Linux discovery, and the S3 and H723 passed on `cee521aa` with 466 seconds of
overlap and verified restoration. M10 can use the board selection and lock
contract and review the physical pin declarations. The earlier S3 nightly
passed 58 cases with one explicit-image OTA deferral. See the [bench procedure](../../docs/bench.md#hil-runner-and-recovery)
and [bench follow-ups](../hardware-checklist.md#m8-two-board-hil-qualification).

**M12a (planning metadata and SDK model).** The generator produces
`host/data/planning.json` from the normalized protocol definitions.
The host build and packages ship it, and the
[configuration file library](../../host/config_yaml/README.md#planning-catalogue)
can load a custom file. [The SDK](../../host/libdrivelink/README.md#planning-metadata)
exposes configuration descriptors, pin and unit needs, and separate
board and registry checks. The installed SDK consumer builds without JSON.
M12b can pass the catalogue's pin needs to `hwcaps::claimsFor`.
M12c supplies the connected snapshot and each desired aux node's identity.
A declared aux board with no HELLO identity comes back unverified and
needs a warning in the planning report. See the [checklist](phase-m12a.md).

**M12b (allocation solver).** The [allocation SDK](../../host/libdrivelink/README.md#allocate-a-configuration)
takes the desired configuration and resolved baseline or live snapshot,
preserves unlisted patch entries (and supports `reset_defaults` and offline
`offline_link_pins`), solves fixed domains without charging work budget, and
distributes budget across remaining domains by fair-share rollover (simpler/aux
domains before fixed-AF domains). Diagnostics carry `AllocationDiagnosticSeverity`
(`Error` before `Warning`) and `Error` conflicts attribute proven pool bounds or
exact colliding pin/unit/channel fields while avoiding strap/reset-unsafe pins
for automatic assignments. M12c passes declared or verified aux boards, uses the
resolved input shape for patches and the effective layout for expansion, and
formats the allocation status, severities and diagnostics. Allocation needs
catalogue v2; `test_allocation_solver.cpp` runs in `native`, `host-win` and
`host-linux`. See the [M12b checklist](phase-m12b.md).

**M12c (`config plan`).** The [CLI](../../host/cli/README.md#plan-pin-and-unit-assignments)
plans full files and patches offline or against the connected pending layout.
Reports show solved fields and diagnostics. An optional output path writes an
ordinary YAML file for validation, diff and apply. The planner uses the shared
M12b allocation SDK and the shipped catalogue, and it can reserve a custom
offline UART pair. Connected aux plans use board declarations and report them
as unverified. The command reads device state without taking a lease or
creating a telemetry group. See the [checklist](phase-m12c.md).

## Notes for later phases

- **M13.** Revisit live aux identity verification when planning GUI auto-assign.
  The CLI fallback is a declared board with an unverified warning. A read-only
  identity source is needed before a live identity can replace the declaration.

- **All phases.** Nothing in the repo may be named `aux`, with or without
  an extension: Windows reserves the name. Never use a bare `git stash` in
  worktrees.
- **All phases.** Aux Phases 9–12 and HIL C1–E also PR into `main`. Expect
  conflicts with them in `tools/validate.py`, `docs/bench.md`, `host/test/`
  and `aux_controller/`. M1's path move touches nearly everything, so land
  it while few PRs are open, and tell the user before starting.
- **M1.** Verify the private nightly's existing `tools/hil.py` integration
  from the tested commit (D-78).
- **M1, M7.** Host tools that assume the ESP32 (checked 2026-12-10):
  - `host/agent/src/ports.cpp` recognises only `303a:1001` (S3 native USB)
    and `1a86:55d3` (CH343), and names devices `esp-*`;
  - `tools/package_fw.py` uses `esptool merge_bin` and the Xtensa
    `addr2line`;
  - `tools/bench_fw.py` uses `idf.py` and esptool, checks for `ESP32-S3`
    and reads `partitions.csv`;
  - `tools/validate.py`, `tools/dev.py`, `tools/jtag.py` and
    `tools/version.py` also reference IDF or esptool.

  The S3's `firmware/targets/esp32s3/sdkconfig.defaults` sets the target,
  octal PSRAM, 16 MB flash, rollback and the USB-Serial-JTAG console (the
  console part changes in M5).
- **M2.** What was already platform-free on 2026-12-10, about 74 % of
  first-party firmware lines:
  - `pid`, `cascade`, `velocity_estimator` and `mod_mock`;
  - `core` except `src/idf/`, and module logic except each `src/idf/`;
  - the `diag` protocol and table, and `protocol/`.

  The native suite (`firmware/test/native/CMakeLists.txt`, with only the
  `esp_log.h` and `sdkconfig.h` shims) and vdev (`host/vdev/CMakeLists.txt`)
  already build them on a second platform.
- **M2.** Where IDF leaked into shared code before M2a (design §4 has the plan):
  - `core/src/idf/core_link.cpp` calls `uart_comm::UartComm` and FreeRTOS
    queues directly, and reads the device id from the eFuse MAC and the
    build id from `esp_app_desc`;
  - `mod_bus/src/idf/hardware_bus.hpp` and `bus_spi.cpp` are whole IDF
    classes, and `bus_spi.cpp` hard-codes `SPI2_HOST`/`SPI3_HOST`; only
    `mod_bus/priv_include/hardware_bus_logic.hpp` is pure;
  - `core/src/link_settings.cpp` checked `gpio_policy::kEsp32s3Allowed`,
    and `core_config.hpp` defaulted to the S3 masks (both on the `hwcaps`
    board since M3b);
  - `diag/include/diag.hpp` includes `esp_err.h`, `esp_log.h` and
    `sdkconfig.h`; the public headers of `rtos_util` (`stoppable_task.hpp`,
    `task_timer.hpp`, `tick_util.hpp`) and `uart_comm` use `esp_err_t`,
    `esp_timer`, FreeRTOS and `sdkconfig.h`;
  - `motor_hw_idf.cpp` compares `core_os::Err` with `ESP_OK`;
  - `core/src/idf/core_config_idf.cpp` maps Kconfig into `CoreConfig`.
- **M2.** `aux_controller/targets/esp32s3/CMakeLists.txt` pulls
  `firmware/components/motor_hal`, `rotary_encoder_hal`, `servo_hal`,
  `rtos_util`, `pid`, `cascade` and `velocity_estimator`. Moved paths must
  be updated there, and `aux-s3` is in the gate.
- **M3, M4b2.** The aux model being replaced:
  - `aux_common::Board` (`aux_controller/common/include/drivelink/aux_common/board.hpp`)
    with `checkBoard()` and `checkConfigure()`;
  - HELLO's `PinEntry`/`Capability` (`protocol/include/drivelink/protocol/aux_link/session.hpp`);
  - `PeripheralKind` (`aux_link/channels.hpp`).
- **M4.** Where v12 is S3-shaped (checked 2026-12-10):
  - GET_INFO is in `docs/protocol/core.md` (System, family 1);
    `device_id` is `std::array<uint8_t, 6>` in
    `protocol/include/drivelink/protocol/identity_codec.hpp`;
  - describe walks the whole `defs::kTypeTable` in
    `core/src/command_service.cpp`, and `tools/gen/descriptor_hash.py`
    gives one hash for every build;
  - pins and units are checked by the `hwcaps` `LayoutChecker` in
    `core/src/layout_validation.cpp` (M4b1), and the gpio and unit flag
    rules are in `tools/gen/model.py` (`GPIO_NONE = 0xFF`);
  - the loop `core` enum is in `protocol/defs/loop.yaml` and
    `core/include/core/loop_instance.hpp` (`LoopCore`);
  - the default link pins 43/44 appear in `protocol/defs/system.yaml` and
    `host/libdrivelink/include/drivelink/link.hpp`. `isLinkPinAllowed` and
    `linkValid()` ignore `Board::link_transport`, so on a board without a
    UART link (the WeAct, `usb_cdc`) any non-reserved pin pair passes, and
    the factory link 43/44 closes `PC11`/`PC12` (codes `0x2B`/`0x2C`) to
    modules through `closed_pins` (M4a, item 9);
  - the I2C `unit` of `bus.i2c` and `imu.bno055` (`port` before M4b1) is
    the hwcaps unit, so STM32 I2C1 is 1;
  - the diag record's `esp_err i32` is in `docs/protocol/diag.md`, and
    `docs/protocol/imu.md` refers to it;
  - OTA: `protocol/include/drivelink/protocol/ota_image.hpp` parses the ESP
    image (magic `0xE9`, chip id, `esp_app_desc`, ELF SHA) and fixes
    `kOtaSlotBytes` at 4 MiB; `host/libdrivelink/src/ota.cpp` expects "a
    complete unsigned ESP32-S3 application .bin"; `docs/protocol/ota.md`
    defines the running hash as `app_elf_sha256` and the error field as an
    `esp_err_t`;
  - when a v13 change touches what the Python HIL reference
    (`firmware/test/uart_comm/protocol.py`) implements, it changes in the
    same PR (`protocol/CLAUDE.md`).
- **M4a.** The bench flashes the S3 through COM3's CH343 with DTR/RTS
  (`docs/bench.md`), and COM4 is the native USB. Reboot-to-loader enters ROM
  download mode from firmware; check which port the ROM then serves on and
  how the bench reconnects afterwards.
- **M4b2.** Since M4b1 the S3 pools take only the units they are given:
  the aux S3 target passes the `kAnyUnit` planner's `unit` and `freq_slot`
  (`aux_controller/targets/esp32s3/main/s3_hal.cpp`), so M4b2 changes where
  the units come from (`aux_link/channels.hpp`, the aux devkit board files,
  `configure_check.cpp`), not the pools.
- **M7.** The board loader does not yet check that an `external_flash` bus
  and unit exist on the MCU. The WeAct's default layout has its two loops
  on core 0 and no modules; the boot already builds it (D-89).
- **M4b2.** The aux devkit boards exist as hwcaps YAML
  (`esp32s3_aux_devkit_{spi,i2c}.yaml`) and `aux-native` checks them against
  the board files (`test_s3_target.cpp`); M4b2 replaces the board files with
  them. The `aux_*` pin types still lack `function` keys.
- **M6, M7 (resolved in M6).** Arm GNU Toolchain `14.3.rel1`, `vendor/`, and `STMicroelectronics` LL/CMSIS/FreeRTOS sources are now in place (`tools/setup_windows.py arm`, `tools/bench_fw.py h723` reading `DRIVELINK_STM32_PROGRAMMER_CLI` with separate `bench-h723.lock`), and M6 verified LDO `PWR_CR3` handling (app-only single-write) and `0x1FF09800` ROM DFU entry on hardware. ST's `LL_RCC_GetSystemClocksFreq()` leaves `CPUCLK_Frequency` unset (`0`), so `queryClockRates()` computes CPU clock from `SYSCLK_Frequency` via `D1CorePrescTable`.
- **M7, M9.** `UID_BASE` (`0x1FF1E800`) is blocked by MPU Region 0 (4 GB background deny); add a Read-Only MPU region before reading device identity. `PWR_CR3.USB33DEN` is a valid second `PWR_CR3` write (only the supply-configuration bits are write-once). Reset the USB OTG core via `AHB1RSTR` before starting TinyUSB, and add a boot counter / crash-loop guard in the reserved handoff words so an early crash shows its LED code before rebooting. M9 adds an RW MPU flash window with cache maintenance when programming flash, a flash image CRC + fault handler for flash ECC errors during app validation, and support for hardware-IWDG boards (`IWDG1_SW = 0`). M11 must zero/initialize SRAM4 BDMA and unused D2/AXI SRAM buffers before DMA/BDMA reads them.
- **M7, M9, M11.** `PLL1Q` (`48 MHz` for USB) is also the default kernel clock for `SPI1/2/3` and `SDMMC1`. Since M7b's planning the NOR is the OCTOSPI1 W25Q64 on the `HCLK3` kernel clock (D-107), so this caps only the unused `SPI1` W25Q64 and M11's SPI buses; move USB or SPI to `PLL3` inside `kClockPlan` (`target_config.hpp`) when they need more.
- **M7c, M9, M10, M11.** M7b's implementation (D-107 to D-113) sets the
  following contracts for later phases:
  - **M7c:** report initialization errors from M7b's saved `KvInitResult`
    via `NvsInitFailed` without calling `kvInit()` again; review output
    handling before watchdog reset separately; measure stack high-water
    marks for `watchdog`, `timer_service`, and the littlefs/config task via
    structured `GetTaskStats`; run M7a's deferred bench checks.
  - **M9:** reuse `firmware/platforms/stm32/nor/` and `octospi/` in the
    loader, with slots from `memory_map.json`.
  - **M10:** TIM5 is board-reserved (`reserved_units`) and TIM6 is free.
  - **M11:** the SPI1 W25Q64 stays reserved and unused.
- **M7.** VBUS reaches no MCU pin on the WeAct board (schematic V1.2,
  checked in M3b), so the board can't sense a cable detach. The detach
  rule relies on the suspend or bus reset it sees (D-73).
- **M7.** Without a probe, a fault before USB enumerates shows only as the
  LED code. Write the crash record and blink the code before USB starts.
- **M7, M9.** AN2606 Pattern 10 `0x1FF09800` for ROM DFU entry and software-started `IWDG1` stop on system reset were confirmed on hardware in M6; the app must **never** jump directly to `kRomDfuBase` (a running software `IWDG1` cannot be stopped without reset and would reset ROM DFU after ~4 s) — instead set the `HandoffBlock` DFU request, flush ECC, and call `NVIC_SystemReset()` so only the sector-0 loader calls `stm32_cm7::jumpToVectorTable(kRomDfuBase)`.
- **M7.** The detach test disables the board's USB device from the PC
  (D-73). Whether Windows then stops sending frames, so the board sees a
  suspend or reset, is unverified: if not, stop and ask.
- **M10.** Review the WeAct's physically unconnected pins before qualifying
  its outputs. The H723 bare and parallel runs passed in M8. Harness v1 remains
  wired to the S3. See the [M8 bench follow-ups](../hardware-checklist.md#m8-two-board-hil-qualification).
- **M9.** Aux Phase 10 also needs a bootloader. Its pure part (image
  checks, slot state machine) is shared (D-42). Whichever phase comes first
  writes it.
- **M10.** Aux Phase 9's F411 timers use the same TIM driver (D-6);
  whichever phase comes first writes it. The force contract to keep is in
  `firmware/platforms/esp_idf/motor_hal/include/esp_motor.hpp` (`forceLow()` holds whatever `write()`
  does, register writes only, no lock), now with shared timers (D-67).
