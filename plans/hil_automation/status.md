# HIL automation — Status

[Design](design.md) · [Roadmap](roadmap.md). Phases A1–B1 were PRs into the
`hil_automation` feature branch (cut from `aux_controller` at `d4b85be` on
2026-12-07), which merged into `aux_controller` (#220) and reached `main`
with the early aux promote on 2026-12-10; the branch is retired. Phases C1–E
use the RP2350 Pico 2 fixture; each is now a PR into `main` from
`hil_automation-phase-<id>`, branched from `main`.

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase.

| Phase | Scope | State | PR |
|---|---|---|---|
| Plan | Design, roadmap and status | merged | [#200](https://github.com/taruntom1/drivelink_v2/pull/200) |
| A1 | Bench library ([plan](phase-a1.md)) | merged | [#201](https://github.com/taruntom1/drivelink_v2/pull/201) |
| A2 | pytest harness, inventory and lock ([plan](phase-a2.md)) | merged | [#202](https://github.com/taruntom1/drivelink_v2/pull/202) |
| A3 | Runner, evidence, stack gate, safety rule text ([plan](phase-a3.md)) | merged | [#204](https://github.com/taruntom1/drivelink_v2/pull/204) |
| A4 | Conformance suite, affected selection ([plan](phase-a4.md)) | merged | [#208](https://github.com/drivelinkorg/drivelink_v2/pull/208) |
| B1 | Nightly and dispatched runs ([plan](phase-b1.md)) | merged | [#209](https://github.com/drivelinkorg/drivelink_v2/pull/209) |
| C1 | Fixture firmware skeleton, protocol, reset lines, harness v1 ([plan](phase-c1.md)) | merged | [#252](https://github.com/drivelinkorg/drivelink_v2/pull/252) |
| C2a | Capture, GPIO, quadrature, Protocol v2, FixtureClient v2 ([plan](phase-c2a.md)) | merged | [#254](https://github.com/drivelinkorg/drivelink_v2/pull/254) |
| C2b | [Harness v1 qualification and live fixture coverage in nightly](phase-c2b.md) | merged | [#255](https://github.com/drivelinkorg/drivelink_v2/pull/255) |
| D | Plant, BNO055 and UART emulators | planned | |
| E | Aux bus tap and fault injection | planned | |
| Promote | `hil_automation` → `aux_controller` (#220), then `main` with the aux promote | merged | [#221](https://github.com/drivelinkorg/drivelink_v2/pull/221) |

## Decisions

Decided with the user on 2026-12-07 during the brainstorm.

- **Where runs execute.** A local runner (`tools/hil.py`) on the bench PC,
  plus a self-hosted GitHub runner. The self-hosted runner runs nightly
  and on maintainer-dispatched refs, never on `pull_request`.
- **Fixture.** RP2350 (Pico 2 class), with RP2040 as the fallback.
- **Pin safety.** Standing approval for pins the inventory declares,
  under design §9's conditions. Powered tests still ask per run. The
  wording goes into `CLAUDE.md` and `docs/bench.md` in A3. Until then the
  present rule holds.
- **Loopback.** No DriveLink self-loops. The DriveLink↔fixture harness is
  the loopback. The fixture keeps a self-qualification loop, and the S3↔S3
  aux harness stays (design §11).
- **Branching.** `hil_automation` comes from `aux_controller`. Each phase
  is a PR into it. Superseded on 2026-12-10: the remaining phases branch
  from `main` and open their PRs into `main`.

Decided with the user on 2026-12-10.

- **Fixture for all HIL work.** The RP2350 is the only HIL fixture. It
  replaces the STM32H723 that aux Phase 12 named (roadmap, Phase E; design
  §12.5), so the H723 is free for other work. The planning documents live in `plans/hil_automation/`.

## Handoffs

One short note per finished phase or sub-phase:

- what later phases can now use, with links to the READMEs,
- known limits,
- deviations from the design.

**Plan.** PR #200 added the design, roadmap and status.

**A1.** The [bench library](../../host/test/bench/README.md) is available for
A2's fixtures. Shared layout recovery applies to the TCP and PTY vdev
workflows as well as physical serial. The IMU calibration refs belong to the
temporary IMU instance and are removed with it. The vdev model, async and link
tests also use the shared launcher. `gen`, `native`, `host-win` and
`host-linux` passed. Physical checks are recorded in the
[hardware checklist](../hardware-checklist.md#hil-phase-a1-bare-board-regression).

**A2.** The [HIL pytest harness](../../host/test/hil/README.md) (`--target vdev|bench`,
strict `@pytest.mark.hil`, explicit `HIL deferred tests` summary and `deferred.json`,
`evidence`, `layout`, `console`/`aux_console` fixtures) and the
[bench library](../../host/test/bench/README.md) `inventory` (`bench.local.toml`,
template in [bench.example.toml](../../docs/bench.example.toml)) and `lock`
(`build/hil/bench.lock` with stale-PID takeover) modules are ready for A3's
`tools/hil.py`. All §8.1 workflows and the 22 `uart_comm` tests under
`image='hil-app'` are collected in `host/test/hil/`, with `host-hil-harness-unit`
and `host-hil-vdev` replacing `host-identity`, `host-servo` and `host-aux` while
retaining `host-integration`. `gen`, `native`, `host-win` and `host-linux` passed
with zero compiler warnings, and the 13 bare normal-image tests passed on COM3
after fixing `smoke_safety_firmware.py`'s stale `accepted=(1,)` expectation on
`limits.loops` capacity rejection to `accepted=(4,)` (`Result::NoMemory` /
`Detail::Capacity`). Pin-driving, `bench`/`hil-app` image, COM4 console stack,
and OTA binary checks remain deferred.

**A3.** The main-board runner manages the normal, bench and UART HIL builds,
uses the shared bench lock, restricts standing approval to GPIOs declared
unconnected, and records each attempt, restore checks and recovery paths.
See [automated runs](../../docs/development.md#automated-bench-runs) and
[bench recovery](../../docs/bench.md#hil-runner-and-recovery). The local
gen, native, aux-native, host-win and hil-unit checks passed. All three
firmware images built with verified identities. Hosted CI checks the full
matrix. COM4 and a verified bench inventory were unavailable. The two
bare-bench passes, real UART HIL campaign and per-image stack baseline are
recorded as deferred in the [hardware checklist](../hardware-checklist.md#phase-a3-automated-criteria).
A 2026-12-08 review fixed the Windows guarded flash (wrong interpreter, and
PID-based delegation broken by venv launchers) and a recovery record that a
failed restore flash could leave uncleared. It moved run folders beside the
shared lock, and made `preflight` and `bench_fw.py` flashes honour the lock.
Five hardware-only questions it raised joined the A3 gate in the checklist.
Later phases can rely on `bench.lock.require_bench_access` for any new bench
entry point. PR #204 merged on 2026-12-08 after three CI fixes: the offline
aux recovery tests isolate the bench lock, the GUI OTA lost-reboot test waits
for a refreshed status, and GUI cleanup checks wait for vdev to release its
client slot (`Fixture::groupsAfterDisconnect`). B1 completed the physical A3
gate and seeded the per-image stack baselines. See the
[hardware checklist](../hardware-checklist.md#phase-a3-automated-criteria).

**A4.** Descriptor-driven module conformance ([test_conformance.py](../../host/test/hil/test_conformance.py),
[_conformance.py](../../host/test/hil/_conformance.py)) exercises all hostable
module types via `drivelink-cli types` (auto-wiring `ref` companions, checking
defaults, bounds/clamping, wire refusals, `save`+`reboot` persistence, live
sweeps, 0-arg no-blob actions, and clean layout removal). On `vdev`
(`test_conformance_pinless` in `host-hil-vdev`), all 12 registered types pass
while the 5 hardware-only entries in `kTypeTable` are recorded in
`unregistered`; on `bench`, `test_conformance_pinless` and pin-gated
`test_conformance_gpio` split pinless and `harness.unconnected` GPIO types, and
peer/sensor types (`imu.bno055`, `link.aux`, `*.aux_*`) are documented in
`BENCH_EXCLUSIONS`. `tools/hil.py` adds `affected BASE [--worktree] [--json]`
and `run --affected BASE [--worktree]` for path-based suite and `-k`
selection, and [adding-a-module.md](../../docs/adding-a-module.md#3-checks)
documents the conformance and `AFFECTED_RULES` steps. On 2026-12-08, physical
bench conformance passed on COM3 (`1cdbd446ff38`, unloaded with
`unconnected = [39, 40, 41, 42, 47]`, run `20261208-100353-c2fb205`: 5 pinless +
5 local GPIO module types verified with 0 reruns, normal firmware and disarmed
layout restored, reviewed via `hil.py review`, and logged in
[hardware-log.md](../hardware-log.md)), after fixing `SlotFlash.program` in
`tools/bench_fw.py` to set `loader.sync_stub_detected = True` so `esptool v4.11`
reuses the verified stub loader instead of failing on double upload (settling
that A3 physical-gate review question in the
[hardware checklist](../hardware-checklist.md#phase-a3-automated-criteria)).
The [#208 review](https://github.com/drivelinkorg/drivelink_v2/pull/208#issuecomment-7514565666)
then made the run account for every type (`EXPECTED_UNREGISTERED`,
`check_accounting()`), classify every 0-arg action (`ACTION_POLICY`), plan its
recovery record before any change, tighten `--affected`, and guard the flash's
esptool 4.x dependency ([plan step 7](phase-a4.md#steps)). Bench conformance
passed again from a clean tree: run `20261208-112614-04187c9` (`dirty: false`).

**C1.** The RP2350 Pico 2 HIL fixture skeleton ([fixture README](../../fixture/README.md),
[Fixture Protocol v1](../../fixture/docs/protocol.md)) and host integration
([bench library README](../../host/test/bench/README.md)) are ready for C2 and
M8: `FixtureClient` (COBS + CRC-16/CCITT-FALSE, bulk-stream demuxing, strict
`proto_ver == 1`), generalized `bench.lock` (`resource_lock_path`,
`fixture_lock_path`, `require_fixture_access`), extended `[fixture]` inventory
(`FixtureSpec.board_id`, `picoboot_serial`, `reset_targets`),
`tools/bench_fw.py fixture` (`picotool`), `tools/bin2uf2.py`, pinned
`pico-sdk` `2.2.0` + `picotool` `2.3.1` (`setup_windows.py`,
`setup_linux.sh`), the `fixture` validation check & CI job, and `/hil-phase`.
Known limits: C1 firmware implements `HELLO`, open-drain `RESET_TARGET`
(`GP18–21`), `SELF_QUAL`, and `REBOOT_TO_BOOTSEL`; bulk streams (`0x80–0xBF`),
signal capture, quadrature output, I2C target, and UART channels belong to
C2/D/E. Bench checks 6a–6c passed on Pico 2 `4BDA4C051B115DBB` (`COM11`) and S3
`1cdbd446ff38` (`COM3`) using direct wire jumpers without `330 Ω` series
resistors ([hardware log](../hardware-log.md)). Deviations from design §12.5:
`servo` moved from S3 `GPIO41` to `GPIO16` so both BNO055 pins (`41/42`) stay
free; C1 wires only self-qual and S3 `EN`/`GPIO0` reset lines so bare-board
conformance stays valid until C2 qualifies wired `harness.roles`.

**C2a.** The RP2350 fixture firmware ([fixture README](../../fixture/README.md),
[Fixture Protocol v2](../../fixture/docs/protocol.md)) and host client
([bench library README](../../host/test/bench/README.md)) now expose
cycle-locked `pio0` 30.0 MHz (`33.33 ns`) edge capture with 4,096-word DMA rings,
`RXSTALL`/ring overflow tracking, on-fixture `ChannelSummary` reductions, and
`0x81` `BULK_EDGE_STREAM` reassembly; firmware-enforced `PinPolicy` (`ReadOnly`
refusals on `GP6–8`/`GP2–3`, `ResetOnly` on `GP18–21`); `pio1` 150 MHz (`6.67 ns`)
quadrature + glitch generator (`1 Hz–500 kHz`, `TXSTALL` detection, safe Hi-Z
teardown on disconnect/reset); `LoopPinOps` `GP0` handoff guard with native
fault-injection tests; `GET_CLOCK` + `verify_host_clock`; and host reversal,
DISARM-to-safe (`≤ 10 ms`), and watchdog (`[98, 115] ms`) reduction helpers.
Known limits: C2a keeps Harness v1 signal pins (`GP6–10` → S3 `39, 40, 16, 17, 18`)
unwired until C2b; current self-qual and reset jumpers remain direct wires
without `330 Ω` resistors (not on hand). Bench verification 5b–5d passed on
Pico 2 `4BDA4C051B115DBB` (`COM11`, `0.3.2+g408d2fd`), `C:\hil\bench.local.toml`
now carries `[fixture]`, and `COM3` (`1cdbd446ff38`) now runs `main` Core v13
`normal` (`0.3.2+g408d2fd`, `flags=4` saved loops-only layout, disarmed).

PR #254 includes the review follow-ups for both C1 and C2a. C2b must stop captures within 70 s, confirm complete stream evidence, and map target timing markers into the fixture timebase before applying the safety limits. Use the inventory-bound reset context with target-then-fixture ownership. The Pico evidence above predates these fixes. The updated build needs the [fixture verification checks](../hardware-checklist.md#fixture-review-follow-up-verification) before wired qualification.

**C2b.** RP2350 Harness v1 (`GP6–10 → S3 GPIO39, 40, 16, 17, 18`, `GP18 → S3 EN`, `GP19 → S3 GPIO0`, `GP0→GP2`, `GP1→GP3`, `330 Ω` series resistors, common `GND`) is qualified and active in both `fixture` and `nightly` suites (`test_fixture.py`, 9 cases covering `SELF_QUAL` v2, PWM sweep, servo sweep/`stop_pwm`/`hold_park`, reversal, DISARM `≤ 10 ms`, watchdog `[98, 115] ms`, signed quadrature `±70k` / `500 kHz` / invert / `1000 & 10000 ns` glitch filters, `25 kHz + 50 Hz + ≥ 60 s` cross-clock sanity, and intentional `bench-stall` single `EN` pulse recovery). `tools/hil.py` holds `bench.lock` strictly before `fixture.lock`, records both board identities in `report.json`, and hard-fails missing fixture hardware/roles or failed `SELF_QUAL` when `fixture` is in `equipment.tags` (non-`fixture` inventories still report fixture cases deferred). `fixture/src/capture_hw.cpp` and `quad_hw.cpp` fix RP2350 DMA `transfer_count` sampling before `dma_hw->abort`, and `FixtureClient.capture_stop()`/`capture_read()` clear active state on `70 s` expiry. Live bench runs passed with 0 reruns on `2026-12-14`: `--suite fixture` (`20261214-121031-b948987`: `9/9` pass) and `--suite nightly` (`20261214-121343-b948987`: `58/58` pass, `1` deferred `test_ota_bench`, normal min stack `1552 B`, bench `1560 B`), both verified via `hil.py review` with normal firmware, saved `1000/100 Hz` layout, disarmed state, and `bench-crash` refusal restored ([hardware log](../hardware-log.md)). Open hardware notes: physical `20 ns` waveform (no scope/LA) and host-only USB bus-reset/suspend without VBUS removal (non-admin `pnputil` returned `Access is denied.`; `!dtr` and physical USB unplug/replug teardowns passed).

**Multi-controller M8.** `hil.py --board` selects one installed main-board
entry per run. The ESP32-S3, WeAct, and Pico retain their own locks. S3 runs
keep Harness v1 and the UART HIL suite. H723 runs use app-only DFU, pinless
conformance, CDC and clock checks, and H723 stack evidence. The private
workflow companion reports both boards from the same SHA and shares a
verified host build. See the [M8 plan](../multi_controller/phase-m8.md) and
[deferred bench gates](../hardware-checklist.md#m8-two-board-hil-qualification).

## Notes for later phases

- **Multi-controller support (planned 2026-12-10,
  [design](../multi_controller/design.md), [roadmap](../multi_controller/roadmap.md)).**
  - Neither main MCU keeps a text console (D-38). Multi-controller M4c moved
    the A3 stack gate and the loop-affinity smoke onto structured data read
    over the link (`GetTaskStats`), and M5 retired the S3 console and removed
    `MainBoard.console` / the main `console` fixture (only `aux_console`
    remains).
  - M8 selects one main-board inventory entry for each run. Board kind
    determines the lock and flash method. The private nightly invokes both.
  - M1 moves the S3 IDF project to `firmware/targets/esp32s3/` and renames
    the firmware checks (`fw-s3`, …), which touches `tools/hil.py`,
    `bench_fw.py` and validation. The private nightly uses the existing
    `tools/hil.py` interface at the tested commit (multi-controller D-78).

- **Promoted early (2026-12-10).** The work so far reached `main` through
  the `aux_controller` promote; `hil_automation` and its CI push trigger are
  retired. Remaining phases branch from `main`, with no sync step. Aux
  Phases 9–12 also go into `main`, so expect conflicts in `host/test/aux_*`
  and `docs/bench.md` between open PRs of both lines.
- **Nightly.** The private control repo now resolves `main` for scheduled
  runs and comments on PRs whose base is `main`
  ([drivelink-hil-ops#1](https://github.com/drivelinkorg/drivelink-hil-ops/pull/1)).
- **CI.** A3 added the `hil-unit` check and CI job. Each phase PR into
  `main` is its gate.
- **A2.** pytest 9.2.0 is available on the Windows bench PC and pytest 9.0.2
  in Ubuntu 26.04 WSL. The host workflow and `tools/setup_linux.sh` do not
  explicitly provision pytest. Ensure CI installs it when the new harness
  starts using it. The A1 library tests use `unittest`.
- **A2.** Windows serial traps from `docs/bench.md` that the harness must
  handle:
  - The first open after a flash resets the board and loses the first
    command.
  - Status frames queue up on the CH343, so never time anything with host
    clocks.
  - Native USB DTR/RTS transitions can trigger `ESP_RST_USB` if opened. Open
    any aux console capture (`COM5`) with DTR/RTS inactive.
- **A2.** The host PC bugchecked (0xD1) once on the CH343. The runner's
  rerun-once rule covers it. Count reruns so a pattern shows.
- **A3.** `wsl_serial.py run` takes COM3 away from Windows while it is lent.
  The lock must cover it, and agent/ROS suites need their own image and lend
  steps.
- **A3.** `bench_fw.py` builds `bench|normal|xip|debug|ota-image`. The
  HIL app (`firmware/test/uart_comm`) has no mode yet.
- **A3.** Keep `-p no:pytest_embedded` in `host/test/hil/pytest.ini` (or pass
  `PYTEST_DISABLE_PLUGIN_AUTOLOAD=1`) so ESP-IDF's `pytest-embedded` plugin does
  not collide with `--target`; CMake uses `Python3_FIND_STRATEGY LOCATION` /
  `Python3_FIND_REGISTRY LAST` so `PATH`'s Python matches CI. On Windows, running
  Debug host binaries directly requires `C:\Qt\Tools\mingw1310_64\bin` on
  `PATH`.
- **A3.** Detailed HIL run execution logging (runner step logs, CLI command
  transcripts, log retention) was scoped to A3 alongside `tools/hil.py` and
  `report.json`.
- **C1.** Pinout settled in [phase-c1.md](phase-c1.md) (`servo` moved `GPIO41 -> GPIO16` so both BNO055 pins `41/42` stay free; 4/5 aux I2C, 10–13 aux SPI, 14/15 `boot0` avoided).
- **C2b.** Harness v1 is wired and qualified in `C:\hil\bench.local.toml` (`revision = "v1"`, `tags = ["bare", "fixture"]`, bare `pwm=6`, `dir=7`, `imu_sda=8`, `imu_scl=9`, `fixture_roles = {pwm=39, dir=40, servo=16, enc_a=17, enc_b=18}`, `14` eligible `motor_smoke.POOL_PINS`). Next phase: [Phase D](phase-d.md) (plant, BNO055 and UART emulators).
- **M8.** Build multi-board inventory and per-board locks directly on `bench.lock.resource_lock_path("<board>")` (`build/hil/bench-<board>.lock`) and `fixture_lock_path()` (`build/hil/fixture.lock`) plus `[fixture]` (`FixtureSpec.reset_targets`, `board_id`, `picoboot_serial`). H723 stays unwired in Harness v1 (`target_id` reserves room for future H723 reset lines; D-39 prohibits using the fixture as a debug probe).
- **ESP32-S3 images V7** ([phase plan](../esp32s3_images/phase-V7.md)). The S3
  runner builds `normal` and `bench` on r8-xip and adds a `generic` runner
  image (normal firmware on the generic S3 image). Nightly reruns the
  normal-image cases on generic; image-specific paths (`AFFECTED_GENERIC`)
  also run the bare cases there; `hil.py release-check` needs a passing nightly
  on both. pytest gets `--firmware` with the S3 image for the evidence.
- **E.** Decided early (2026-12-10): the RP2350 replaces the STM32H723 in
  aux Phase 12. Phase E's fixture covers the aux Phase 12 digital checks.
- Nothing in the repo may be named `aux`, with or without an extension:
  Windows reserves the name.
