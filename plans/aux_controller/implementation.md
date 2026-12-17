# Auxiliary controller — Implementation plan

How the [design](design.md) gets built: a Phase 0 for CI, then twelve phases,
each one PR (or one PR per sub-phase) into the `aux_controller` feature
branch, then one promote PR into `main`. This file is the initiative's
roadmap: the phase table is in [status.md](status.md), and each phase's
progress, results and handoff in its PR description.

This file gives each phase its **scope**. From Phase 9 on, a phase's plan
is written once in `phase-<id>.md` and linked from its section.

**Promoted early, 2026-12-10.** `aux_controller` was promoted into `main`
after Phase 8 and retired (user decision; see [status.md](status.md#notes-for-later-phases)).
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

Two ESP32-S3 devkits, an STM32F411 board, and a DC motor with a quadrature
encoder. No logic analyzer: bench timing is measured in firmware (timestamps,
counters, a GPIO toggled per exchange where a scope is not needed).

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

- **Scope:** `aux_controller/targets/stm32f411/`: CMake with arm-none-eabi and
  STM32 LL; the **SPI2 slave** with double-buffered DMA and NSS resync; the
  **I2C slave** (interrupt-driven, with the F4 I2C errata in mind, a timer for
  SCL-low release); timer HAL (encoders, motor PWM, servo PWM, the
  closed-loop control timer); driver enable; the F411 pin table with unsafe
  reset pins; board files for SPI and I2C. The phase adds the `aux-f411`
  check: the pinned Arm GNU Toolchain (a `tools/setup_linux.sh` profile, a
  version-checked Windows install), ST's LL and CMSIS pinned under `vendor/`
  with a notices entry, and its CI step in an existing Ubuntu job. Verify the
  open facts (AF pins, JTAG pulls, no
  Fast-mode Plus) against the datasheet and RM0383, and route the link on the
  ROM bootloader's pins (AN2606) for Phase 11. Repeat the Phase 7 and Phase 8
  disarmed bench checks on the F411 on both buses, and run **two aux on one I2C bus**
  (an S3 aux and the F411, at different addresses): both cyclic, the bus
  budget, stuck-bus recovery with both on the bus, a partial read on one
  while the other keeps its replies whole, and each aux's exchange-start
  offset against its own exchange (the Phase 2 spike had no breadboard to
  join the lines, so it could not show one slave disturbing another's
  transfer). The F411 I2C slave must start each reply at its first byte
  after a partial read (design §5.7).
- **From multi-controller planning (2026-12-10,
  [design](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/design.md)):**
  - The F411's drivers live in the shared `firmware/platforms/stm32/`. The
    general-purpose timer is one IP on F4 and H7, so one TIM driver serves
    both: whichever of this phase and multi-controller M10 comes first
    writes it. The F411's USART, SPI and I2C are older IPs than the H7's,
    so they get drivers of their own there.
  - **Depends on** multi-controller M3 (`hwcaps` board data) and the M4
    promote (the HELLO below). Neither plan waits for the other otherwise.
  - The Arm toolchain and `vendor/` (committed untouched with
    `vendor/MANIFEST`) are added by whichever of this phase and
    multi-controller M6 lands first; the other builds on them.
  - The F411 board data is YAML in `hwcaps/defs/boards/`, using the MCU
    table generated from ST's open pin data. The target sets
    `aux_common::Board::hardware` to the generated table.
  - Build on aux link v3 from M4b2. HELLO reports the table's board ID and
    CRC-32. CONFIGURE carries explicit timer units for the motor, encoder
    and servo. The F411 sends 0xFF in the servo's LEDC timer field.
  - Shared timers on the F411 follow the interrupt-masked force rule of
    multi-controller D-67.
  - Check names stay `aux-f411`.
- **Gate:** CI with the `ci:full` label (a new check and toolchain), and
  `aux-f411` run once locally on Windows, plus the disarmed F411 and
  shared-bus bench checks. Repeat the powered Phase 8 procedure in Phase 12.
- **Notes from earlier phases** (copied from [handoffs.md](handoffs.md) on
  2026-12-17):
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

### Phase 10 — Aux bootloader and updates

- **Scope:**
  - **our own aux bootloader** on the F411: its own flash sectors, the link
    subset (HELLO with the bootloader flag, mailbox exchanges) on the board's
    transport, writing the app region, SHA-256 check before starting the app,
    entry by mailbox request and by NRST with a wait window; the pure part in
    `aux_controller/bootloader/` with native tests, its build in the F411
    target, and `tools/version.py` covering it;
  - the **aux-update core family** (**the next core version**, a wire change,
    asked about before it starts; the feature branch bumps it once, here):
    BEGIN, WRITE, FINISH, ABORT, STATUS; the node's background job with the
    bus handoff while disarmed, pausing every aux on that bus; `VersionMismatch`
    recovery;
  - firmware, host library, CLI, agent, GUI, ROS, vdev, the Python HIL
    reference and `docs/protocol/` changed together.
  - From multi-controller planning (2026-12-10): the bootloader's pure part
    (image checks, slot state machine) is one shared library with the
    STM32H723 main bootloader (multi-controller M9, design §8.3);
    whichever phase comes first writes it. Images carry the DriveLink app
    descriptor of multi-controller design §8.1. Multi-controller M4 also
    bumps the core version (planned as v13); whichever of the two lands
    second takes the next number.
- **Gate:** CI with the `ci:full` label (it changes the `aux-f411` build and
  `tools/version.py`), and `aux-f411` once locally on Windows; updating the
  F411 aux from the host on the bench over SPI and over I2C, including an
  interrupted update. These bench checks may be deferred.
- **Notes from earlier phases** (copied from [handoffs.md](handoffs.md) on
  2026-12-17):
  - Phases 10 and 11: the S3 aux keeps USB flashing (single-app table, no
    bootloader of ours), design §13's open point. An IDF build reads its app
    version at configure time, so a local build dir keeps an old `+g<sha>`
    until reconfigured; HELLO's check compares major and minor only.

### Phase 11 — ROM recovery

- **Scope:** DriveLink-driven recovery of an aux through the STM32 ROM
  bootloader, over **SPI (AN4286) and I2C (AN4221)**: holding every other aux
  on the bus in reset through its NRST, BOOT0 on the bus, pulsing the target's
  NRST, the ROM protocol per bus type, writing the aux bootloader and app,
  lowering BOOT0 and pulsing the target's NRST again so it boots its own
  firmware, releasing everyone. A recovery operation in the Phase 10 core
  family, without another version bump (a user decision: nothing ships
  before promote), with its host parts. Verify the ROM bootloader's I2C
  address and pins (AN2606).
- **Gate:** as Phase 10; recovering an F411 aux with an erased bootloader
  from the host on the bench over SPI and over I2C, with a second aux on the
  I2C bus held in reset. These bench checks can't be deferred.
- **Notes from earlier phases:** Phase 10's notes (S3 USB flashing, the
  app version in IDF builds) apply here too.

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
