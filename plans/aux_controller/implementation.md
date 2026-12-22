# Auxiliary controller — Implementation plan

How the [design](design.md) gets built: a Phase 0 for CI, then twelve phases,
each one PR (or one PR per sub-phase) into the `aux_controller` feature
branch, then one promote PR into `main`. This file is the initiative's
roadmap: the phase table is in [status.md](status.md), and each phase's
progress, results and handoff in its PR description.

This file gives each phase its **scope**. From Phase 9 on, a phase's plan
is written once in `phase-<id>.md` and linked from its section.

**Promoted early, 2026-12-10.** `aux_controller` was promoted into `main`
after Phase 8 and retired (user decision; see [handoffs.md](handoffs.md#notes-for-later-phases)).
From Phase 9 on, read "the `aux_controller` feature branch" below as `main`:
a phase branches `aux_controller-phase-<N>` from `main` and opens its PR into
`main`, with no sync PR first.

Replanned 2026-12-02 for the transport-agnostic design (SPI and I2C together)
and closed-loop aux motors. The PR #150 review decisions (2026-12-03) are in
the scopes below and in the [design](design.md).

---

## Workflow

Phases run with `/phase aux_controller` under the shared
[agent workflow](../../docs/agent-workflow.md). What the aux controller adds
(the core version bump, F411 facts, the aux check rows, `ci:full`, which
phases need the bench before the PR, related initiatives) is in
[workflow.md](workflow.md). The workflow, continuity and CI text this
section held until 2026-12-17 (the feature branch, its path filter and
sync PRs, plans and `Next:` lines in this file) is in this file's history.

---

## Hardware on hand

Two ESP32-S3 devkits, the WeAct MiniSTM32H723 (the main in the aux bench
runs since M11), a **WeAct Black Pill F411CEU6** (on the bench since
2026-12-18: 25 MHz HSE, USB-C on PA11/PA12, flashed through the ROM USB DFU,
D-1), and a DC motor with a quadrature encoder. No logic analyzer or SWD
probe: bench timing is measured in firmware (timestamps, counters, a GPIO
toggled per exchange where a scope is not needed).

---

## Phases

### Phases 0–8 (merged)

Phases 0–8 merged into the `aux_controller` feature branch and reached
`main` with the 2026-12-10 promote; their PRs are in [status.md](status.md).
Their scopes and detailed plans were deleted from this file on 2026-12-17;
they are in the [last version that has them](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/aux_controller/implementation.md#phases).
What later phases still need from them is in each phase's Notes from
earlier phases and in [design.md](design.md).

### Phase 9 — STM32F411 target

Split on 2026-12-18 into four sub-phases (D-7): 9a and 9b run in parallel
(one plan commit opened both, D-8), then 9c, then 9d. Each proves its own
abstraction on the bench, as Part 2 with `/bench-run` (D-9). The original
Phase 9 scope (in this file's history) is covered by 9a–9d together; the
multi-controller items it named are done (M3 `hwcaps`, M4 HELLO with the
board ID and CRC-32, M6 Arm toolchain and `vendor/`, the shared
`firmware/platforms/stm32/` TIM driver, multi-controller D-67's interrupt-masked force).

#### 9a — STM32 platform for the F4, and the F411 skeleton

- **Scope:** the shared STM32 platform builds for the F4 as well as the H7
  (a per-target device-header shim, a common GPIO source, an F411 TIM unit
  table, the IWDG helper shared); shared STM32 CMake functions (CMSIS/LL,
  FreeRTOS, `rtos_util`, tinyusb, ELF finalize) used by the H723; the
  H723's USB CDC transport moved into `firmware/platforms/stm32/usb/` with a
  per-family hook; `bench_fw.py`'s ROM-DFU path shared by `h723` and a new
  `f411`; ST's F4 CMSIS and LL vendored; the `aux-f411` check with an F411
  skeleton image (96 MHz clock plan, FreeRTOS, TIM5 µs clock, IWDG, USB CDC
  console heartbeat). No aux link yet. D-1 to D-4, D-6.
- **Depends on:** 8c.
- **Gate:** `ci:full`; `aux-f411` once locally on Windows; Part 2: the H723
  regression (bare HIL suite, M7a CDC recovery, M7c USB-loss DISARM) and
  the F411 skeleton flashed over ROM DFU, booting and reporting.
- **Plan:** [phase-9a.md](phase-9a.md).

#### 9b — Shared aux runtime and the seam Hal

- **Scope:** the S3 aux's pure helpers (identity, control schedule,
  exchange-start estimates, HAL conversions) into `aux_controller/common/`;
  a new `aux_controller/runtime/` (link task, transport seam, stats lines,
  per-platform adapters for the wake timer, task watchdog, line sink and
  interrupt attribute); an `aux_common::Hal` over the `mod_motor::hw` and
  `mod_servo::hw` seams with a target `BoardIo`; the S3 aux moved onto
  them with no behaviour change (D-11); `aux_hil_bench.py` runs the
  `closed-loop` and `motor` cases with the H723 main, the aux motor and
  encoder pins as harness roles (D-10). D-6.
- **Depends on:** 8c.
- **Gate:** the affected set (no `ci:full`); Part 2: the S3 aux regression
  with the H723 main (M11 cases on SPI and I2C, the `motor` case and the
  Phase 8c disarmed closed-loop checks).
- **Plan:** [phase-9b.md](phase-9b.md).

#### 9c — F411 on SPI

- **Scope:** the F411 board data (`hwcaps/defs/boards/` YAML for an SPI
  and an I2C build, new board IDs in `hwcaps/defs/registry.yaml`, both
  builds reserving SPI2 PB12–15, I2C2 PB10/PB3, USB, the crystals, the LED
  and the driver enable and straps, JTAG/SWD pins flagged unsafe at reset);
  the target's board files as pure headers under `include/` and `boards/`,
  tested in `aux-native`; the F411 link on the shared runtime (the STM32
  adapters: TIM5 `TaskTimer` wake timer, IWDG task watchdog, USB CDC line
  sink) with the seam Hal over `module_adapters`; the **SPI2 slave**
  (a driver of its own in `firmware/platforms/stm32/`, since the F4's SPI
  is an older IP than the H7's) with
  double-buffered DMA (the buffer in flight is never written) and the SPI
  and its DMA reset on every NSS edge; HELLO identity (version, build id,
  UID, a session id that changes every boot without an RNG on the F411).
  Verify against the datasheet, RM0383 and AN2606: the SPI2 AF and the
  slave's maximum clock, the ROM bootloader's SPI pins, the JTAG pin pulls
  at reset. D-4, D-5.
- **Depends on:** 9a, 9b.
- **Gate:** the affected set; Part 2 with the H723 main (D-5): the Phase 7
  and Phase 8 disarmed checks on the F411 over SPI (bare, `steady` at
  10 MHz / 1 kHz, `hello`, `reset`, `link-loss`, `watchdog`, the
  closed-loop disarmed checks), and the console's stats; `reject` and
  `request-cut` on the F411 are deferred to Phase 12 (D-16).
- **Plan:** [phase-9c.md](phase-9c.md).
- **Notes from earlier phases** (copied from [handoffs.md](handoffs.md) on
  2026-12-17; they apply to 9c and 9d):
  - Phases 6 and 9: SPI slave drivers size each queued DMA transfer to at
    least `PreparedReply::rx_capacity` (always a multiple of 4) with TX
    zero-filled past `tx.size()` (LinkSlave's own storage already is, up to
    `rx_capacity`), so unexpected packed transfers and growing START layout
    switches never truncate RX; I2C slaves send filler past `tx.size()`
    rather than stretch SCL. Call `LinkSlave::poll(now)` from a timer (at
    least once per PWM period of the slowest motor) and reload TX when it
    returns `true`. Run `onTransfer`/`onCyclic`/`onMailbox` in task context
    (START and configuration drops open and close channels through `Hal`);
    `poll()` may run in an interrupt. Set `SlaveIdentity::max_command_bytes`
    / `max_state_bytes` to what the transport's buffers hold, and a
    `session_id` that changes every boot.
  - The F411 target can follow the S3 layout: a board type and board files
    as pure headers under `include/` and `boards/`, tested in `aux-native`,
    and SDK code under its own directory. The `Hal` allows allocation in
    opens and closes; the F411 needs none.
  - From multi-controller planning (2026-12-10): HELLO reports the board
    table's ID and CRC-32; CONFIGURE carries explicit timer units for the
    motor, encoder and servo; the F411 sends 0xFF in the servo's LEDC timer
    field; check names stay `aux-f411`.
  - From 9a/9b planning (2026-12-18): the STM32 `BoardIo::releasePin`
    puts a pin back to analog (D-11), and the STM32 runtime adapters are
    the TIM5 `TaskTimer` wake timer, a FreeRTOS critical section, the IWDG
    task watchdog and the USB CDC line sink. `aux_hil_bench.py --main h723`
    already runs `closed-loop` and `motor` from 9b (D-10); 9c teaches it the
    F411's console (its USB CDC port in the inventory) in place of COM5.
  - The F411's link buses are also ROM-bootloader buses (D-4). Check in
    AN2606 whether traffic from the H723 on SPI2 or I2C2 while the F411 sits
    in ROM DFU can make its bootloader pick that bus instead of USB; if so,
    keep the main's aux buses idle (disarmed, link stopped or the main
    held) while flashing the F411, and say so in `docs/bench.md`.

#### 9d — F411 on I2C, two aux on one bus

- **Scope:** the **I2C2 slave** on PB10 (SCL) / PB3 (SDA) (D-4), a driver
  of its own in `firmware/platforms/stm32/` (the F4's I2C v1 IP):
  interrupt-driven, with the F4 I2C errata in mind, a timer that releases
  the bus and resets the peripheral when SCL stays low (the F411 I2C has
  no hardware timeout), each reply starting at its first byte whatever the
  last transfer did (design §5.7), filler past the reply rather than a
  stretched SCL, exchange start from the shared estimator; the I2C board
  build. Verify against the datasheet, RM0383 and AN2606: the I2C2 AFs,
  the ROM bootloader's I2C pins and address (0x39), no Fast-mode Plus,
  PB3 (JTDO) high-Z at reset.
- **Depends on:** 9c.
- **Gate:** the affected set; Part 2 with the H723 main: the Phase 7 and
  8 disarmed I2C checks on the F411 at 400 and 100 kHz (`steady`,
  `sda-held`, `sda-release`, `scl-held`, `i2c-abort`, straps), then **two
  aux on one I2C bus** (the S3 aux and the F411 at different addresses):
  both cyclic, the bus budget, stuck-bus recovery with both on the bus, a
  partial read on one while the other keeps its replies whole, and each
  aux's exchange-start offset against its own exchange. Repeat the powered
  Phase 8 procedure in Phase 12.
- **Plan:** [phase-9d.md](phase-9d.md). Its bench runs the set above only
  (D-21); the rest moved to Phase 12.
- **Notes from earlier phases:**
  - From 9c planning (2026-12-20): the F411's I2C board is 0x30 plus
    straps PB0 (+1) and PB1 (+2), 0x30–0x33 (D-14), and its board file
    and hwcaps table exist from 9c; 9d builds its image. After 9c the
    H723's SPI2 and PD10 reach the F411 and the S3 aux is wired on I2C
    only (D-12): for two aux on one bus, wire the F411's PB10/PB3 to the
    same I2C1 lines and give the S3 its own reset (press its EN). The
    F411 SPI driver's register-model shim (`stm32_f4_shim`) and the
    `aux_hil_bench.py` F411 aux selection are there to extend.

### Phase 10 — Aux bootloader and updates

Split on 2026-12-21 into 10a (the aux side) and 10b (the core family, the
node's update job and the host stack), D-23. The scope below is the whole
phase; each sub-phase names its part.

- **Scope:**
  - **our own aux bootloader** on the F411: its own flash sectors, the link
    subset (HELLO with the bootloader flag, mailbox exchanges) on the board's
    transport, writing the app region, SHA-256 check before starting the app,
    entry by mailbox request and by NRST with a wait window; the pure part in
    `aux_controller/bootloader/` with native tests, its build in the F411
    target, and `tools/version.py` covering it;
  - the **aux-update core family** (**the next core version**, v15, a wire
    change, asked about before it starts; bumped once, in 10b): BEGIN,
    WRITE, FINISH, ABORT, STATUS; the node's update driver, run in its loop
    while disarmed (D-37); `VersionMismatch` recovery;
  - firmware, host library, CLI, agent, GUI, ROS, vdev, the Python HIL
    reference and `docs/protocol/` changed together.
  - From multi-controller planning (2026-12-10): the bootloader's pure part
    shares what fits with the H723 main bootloader (multi-controller M9,
    `firmware/components/fw_update`); images carry the DriveLink app
    descriptor (format 2). Multi-controller M4 took core v13 and the S3's
    V6 images v14, so 10b takes v15.
- **Depends on:** 9d.
- **Notes from earlier phases** (copied from [handoffs.md](handoffs.md) on
  2026-12-17):
  - Phases 10 and 11: the S3 aux keeps USB flashing (single-app table, no
    bootloader of ours), design §13's open point. An IDF build reads its app
    version at configure time, so a local build dir keeps an old `+g<sha>`
    until reconfigured; HELLO's check compares major and minor only.
  - Phase 9 (2026-12-18): the F411 app is linked at `0x08000000` with no
    room kept for a bootloader (D-1); this phase lays out the bootloader
    and app regions in `aux_controller/targets/stm32f411/memory_map.json`.
    The Cortex-M parts the bootloader needs from `firmware/platforms/stm32/cortex_m7/`
    (fault trampolines, the vector-table jump, the ROM jump) are M7-only
    today; split the core-neutral ones into a shared Cortex-M part here
    rather than copy them. 9a's skeleton uses a reset-only fault handler.
  - From 9d (2026-12-20): the F411's link and its I2C clock are build-time
    images (D-20: `spi`, `i2c`, `i2c_100khz`), so an update must write the
    image of the bus it came over, at that bus's clock. The bootloader's
    link on I2C can reuse the platform's I2C v1 target
    (`firmware/platforms/stm32/i2c_v1_slave/`, D-18's reset after every
    own transfer and D-19's 20 ms release) and `aux_common::i2cExchangeStart()`.


#### 10a — Aux bootloader on the F411

- **Scope:** aux link v4 with the update messages (D-27); the shared
  Cortex-M library and the F4 flash driver; the bootloader's pure part in
  `aux_controller/bootloader/`; the F411 relaid out (D-25) with the
  `boot_spi` and `boot_i2c` images (D-29), the entry request and the pin-reset
  window (D-26), the app descriptor and the handoff on the app's boot line;
  `link.aux`'s `AuxInBootloader` (D-28); `aux-f411`, `tools/version.py`,
  `bench_fw.py f411` and the `boot` and `hold` bench cases.
- **Depends on:** 9d.
- **Gate:** the affected set with `ci:full`, `aux-f411` once locally on
  Windows; Part 2 on the bench: boot, window, hold and the 9c/9d
  regression over SPI and I2C.
- **Plan:** [phase-10a.md](phase-10a.md).

#### 10b — Aux updates from the host (core v15)

Split on 2026-12-22 into 10b1 and 10b2 (D-34); 10b3 was added with D-41.

#### 10b1 — Core v15, update driver, library and CLI

- **Scope:** the `AuxUpdate` core family (core v15, D-35); the main-side
  update driver over aux link v4, run in the node's loop (D-37; pure, in
  `mod_aux_link`, with conformance tests against 10a's bootloader core over
  `FakeBus`); entry from a running, version-mismatched or hung app (D-39) and
  from `AuxInBootloader`; the image check against the aux and the bus (D-38);
  host library, CLI, agent, ROS, vdev, the Python HIL reference and
  `docs/protocol/` together.
- **Depends on:** 10a.
- **Gate:** CI with `ci:full`; Part 2 on the bench: updating the F411 aux
  from the host over SPI and over I2C, an interrupted update (host cut
  mid-WRITE, NRST mid-erase) and its recovery, a hung app updated through
  the window, and the S3 aux kept cyclic on the shared I2C bus meanwhile.
- **Plan:** [phase-10b1.md](phase-10b1.md).
- **Notes from earlier phases:**
  - From 10a planning (2026-12-21): every update request is answered at
    once and long work is polled through UPDATE_STATUS (D-27), so the
    driver keeps the session's 16-exchange stall rule; an erase of the
    whole app region takes up to 7.6 s (DS10314 Table 45). The S3 aux
    answers the update requests UNSUPPORTED, so BEGIN for it is refused
    as unsupported. The F411 has one bootloader per bus (`boot_spi`,
    `boot_i2c`) but three app images (`spi`, `i2c`, `i2c_100khz`) whose
    board IDs don't tell the two I2C clocks apart: the clock check is the
    main's or the host's.
  - From 10a Part 1 (2026-12-21): the main-side driver can test against
    the real bootloader core: `aux_controller/bootloader/`'s `Updater`
    behind a `LinkSlave`, with the sectored fake flash and its power cut in
    `aux_controller/test/native/tests/bootloader_fakes.hpp` (the end-to-end
    update in `test_link_slave.cpp` shows the wiring). `link.aux` already
    has the bootloader phase: it reads `program = 1`, polls UPDATE_STATUS,
    retries HELLO every second, raises `AuxInBootloader` (latched, blocks
    ARM) with a `BootloaderHold` record (arg0 the reason) and skips the
    version check for a bootloader; the driver takes over from there. In
    the window any request but UPDATE_STATUS holds the bootloader
    (Requested), so the driver's first request may be UPDATE_BEGIN. BOOT_APP
    is refused (State) unless an image is recorded. A power cut during the
    record sector's erase at UPDATE_BEGIN leaves NoRecord, which a new
    update recovers. An image needs a startable vector table
    (D-33). The bootloaders take about 30,070 bytes (SPI) and 30,320
    bytes (I2C) of their 32,768, so 10b adds nothing to them without measuring.

#### 10b2 — Aux updates in the GUI

- **Scope:** a new "Aux controllers" page with only an update card (D-41),
  and an update dialog over 10b1's library calls: pick an image, see its
  version and target, progress, abort, resume, and the errors with what to do
  next; the version-mismatch override; an update another host left (D-42);
  tests against vdev.
- **Depends on:** 10b1.
- **Gate:** CI; the `gui-backend` and scenario tests on vdev. No bench part.
- **Plan:** [phase-10b2.md](phase-10b2.md).
- **Notes from earlier phases:**
  - From 10b1 (2026-12-22): `auxUpdate()` in `drivelink/aux_update.hpp` blocks
    its caller for the whole update, so it needs a service thread;
    `auxVersionMatches`, `auxUpdateProblem` and the state names are there for
    the dialog. An update whose host went away stays active and refuses ARM:
    show it from STATUS and offer resume and abort. vdev on Windows updates at
    about 1.2 KB/s, so tests use images of a few KB
    (`aux_update_smoke.py`'s `aux_image`).
  - From 11 (2026-12-22, a user decision: no GUI part there): STATUS has a
    `kind`, and the CLI can start a recovery. The dialog must show one as a
    recovery and offer abort, not resume: a stopped one starts over. Starting
    one from the GUI would use `auxRecover()` and `isAuxBootloader()`.

#### 10b3 — The GUI's Aux controllers page

- **Scope:** the rest of the page 10b2 started (D-41), per aux node:
  - status: link state, running version and build, MCU and board, lost cycles,
    reply age and the last refusal, from a subscription held while the page is
    shown;
  - settings: the node's params with Layout's row component, staged and
    reviewed as on Layout, which keeps showing them; the aux board choice moves
    here from Layout, and staged auxes are listed for it (D-51);
  - channels: the instances wired to the node, each linking to Layout.
- **Depends on:** 10b2.
- **Gate:** CI; the `gui-backend` and scenario tests on vdev. No bench part.
- **Plan:** [phase-10b3.md](phase-10b3.md).
- **Notes from earlier phases:**
  - From 10b2 (2026-12-22): the GUI rules keep module-specific code in
    `gui/modules/`, and the status part reads `link.aux` signals: agree the
    rule change while planning.

### Phase 11 — ROM recovery

- **Scope:** DriveLink-driven recovery of an aux through the STM32 ROM
  bootloader, over **SPI (AN4286) and I2C (AN4221)**: holding every other aux
  on the bus in reset through its NRST, BOOT0 on the bus, pulsing the target's
  NRST, the ROM protocol per bus type, writing the aux bootloader (the app
  follows with the normal update, D-45),
  lowering BOOT0 and pulsing the target's NRST again so it boots its own
  firmware, releasing everyone. A recovery operation in the Phase 10 core
  family, without another version bump (a user decision: nothing ships
  before promote), with its host parts. Verify the ROM bootloader's I2C
  address and pins (AN2606).
- **Depends on:** 10b1.
- **Gate:** as Phase 10b1; recovering an F411 aux with an erased bootloader
  from the host on the bench over SPI and over I2C, with a second aux on the
  I2C bus held in reset. These bench checks can't be deferred, except the
  wired BOOT0 line (D-48).
- **Plan:** [phase-11.md](phase-11.md).
- **Notes from earlier phases:** Phase 10's notes (S3 USB flashing, the
  app version in IDF builds) apply here too.
  - From 9d (2026-12-20, AN2606 Rev 71 Table 84): the F411's ROM
    bootloader is an I2C2 target on PB10/PB3 at 0x39 (7-bit; analog
    filter on, up to 400 kHz) and an SPI2 slave on PB12–PB15 (mode 0, up
    to 8 MHz), the link's own pins; it also listens on USART1, USART2,
    I2C1 (PB6/PB7), I2C3 (PA8/PB4), SPI1 and SPI3. The straps (0x30–0x33)
    never reach 0x39.

### Phase 12 — Three-microcontroller HIL

- **Scope:** Run after Phase 11. Use the two S3 devkits as endpoints and
  the RP2350 HIL fixture ([HIL automation](../hil_automation/design.md),
  Phase E) for digital capture and fault injection. It replaced the
  STM32H723 named here before (user decision, 2026-12-10).
  Confirm the actual board's pin access and capture timing, and compare
  clean baseline runs with and without the fixture before fault trials.
  Keep the fixture firmware and repeatable host commands with the reports.
- Capture and decode cyclic and packed exchanges on SPI and I2C. Time
  I2C HELLO end to end and the last valid request to safe output levels
  and the watchdog flag. Verify the first SPI replies after the trip
  for at most one stale response. Measure unloaded servo command,
  stop and park output timing on both buses.
- On SPI, selectively drop the zero-duty frame during reversal while
  capturing PWM, DIR and enable. Require a full PWM period at zero
  before DIR changes. Verify the tripped output stays forced until
  explicit re-arm. Keep motor power off.
- On I2C, capture SDA held, SDA released during clear pulses, SCL held,
  and a controlled abort with both lines high. Verify bounded waits,
  at most nine clear pulses, STOP when permitted, and return to cyclic.
  At each strap, inject a malformed reply and capture a healthy reply
  within the same window. Check reopen suppression and retain the
  abort, clear and reopen counts and recovery times.
- **Gate:** the [Phase 12 digital evidence checklist](../hardware-checklist.md#three-microcontroller-digital-fixture-phase-12)
  and applicable validation rows. Use measured fixture resolution and
  a clean run at each chosen rate to qualify the evidence. Track the
  nominal external-pull-up retest and other equipment-dependent checks
  separately. Complete the [powered closed-loop acceptance](../hardware-checklist.md#powered-closed-loop-acceptance-phase-12)
  on the S3 and F411 before promotion. Record stack margins, control
  timing, step and mode responses, live gains, watchdog and link-loss
  output traces, and physical Tune and ROS teardown.
- **Notes from earlier phases:**
  - From 9c planning (2026-12-20, D-16): `reject` and `request-cut` on
    the F411 over SPI were deferred here from 9c's bench; run them with
    the fixture's captures.
  - From 9d planning (2026-12-20, D-21): I2C `hello`, `reset`,
    `watchdog`, `link-loss` and the disarmed `closed-loop` on the F411,
    the malformed peer reply at each F411 strap (0x30–0x33), and a
    captured mid-reply cut on the shared bus with the S3 and the F411
    (9d's bench shows the partial read only by reset holds and an SDA tap,
    D-22) were deferred here from 9d's bench.
  - From Phase 11 planning (2026-12-22, D-48): a ROM recovery over SPI and
    over I2C with the main's `boot0` pin wired to the F411's BOOT0 was
    deferred here from Phase 11's bench, where the user holds the button.

### Promote

- **Scope:** PR from `aux_controller` into `main` once every phase is merged,
  all CI jobs are green and deferred hardware checks are recorded. It removes
  the Phase 0 filter: the `changes` job and every job's `needs: changes` and
  `if:` gate, the `aux_controller` push trigger, the `--affected` mode, the
  `CI_JOBS` table (with its job `inputs`) and their tests
  (`AffectedTest`, `CiJobsTest`), and the notes in docs/development.md (CI,
  checks before a PR, adding a check) and the root `CLAUDE.md`. As a PR into
  `main` it runs every CI job.
- **Gate:** `main` merged into `aux_controller` first (a last sync PR), then
  `python tools/validate.py full` (a CI change) and every CI job green.
