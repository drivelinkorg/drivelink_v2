---
name: Pin drive
prefix: P
branch_prefix: pin_drive
base: pin_drive
roadmap: roadmap.md
state: active
---

# Pin drive — Workflow

Phases run with `/phase pin_drive [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds.

## Base

The phases work on the integration branch `pin_drive` (D-24), cut from
`aux_controller-phase-11`
([#355](https://github.com/drivelinkorg/drivelink_v2/pull/355), open) after
`main` was merged into it:

- A phase branches from `origin/pin_drive` and its PR targets `pin_drive`.
- **P1 to P4 run under one orchestrating session** (D-25). It agrees each
  phase's plan in the user's place, and merges the phase's PR into `pin_drive`
  once every selected CI job has passed and the review's findings are fixed.
  A phase session never merges, and asks the orchestrator what it would ask
  the user.
- Still the user's: a wire change that isn't approved below, any change to a
  safety rule, driving pins, and every merge into `aux_controller-phase-11` or
  `main`. The PR that takes `pin_drive` into `aux_controller-phase-11` is
  opened after P4 and merged by the user.

## Read

- [design.md](design.md), all of it, in every phase.
- P1: the [hwcaps README](../../hwcaps/README.md) and
  [definitions.md](../../docs/protocol/definitions.md).
- P2: the [STM32 GPIO](../../firmware/platforms/stm32/gpio/README.md),
  [bus_master](../../firmware/components/bus_master/README.md) and
  [mod_bus](../../firmware/components/mod_bus/README.md) READMEs.
- P3: [aux-link.md](../../docs/protocol/aux-link.md) and the
  [mod_aux_link](../../firmware/components/mod_aux_link/README.md) and
  [aux common](../../aux_controller/common/README.md) READMEs.
- P4: [host/gui/CLAUDE.md](../../host/gui/CLAUDE.md).

## Extra rules

- **Approved wire changes:** the `drive` settings (D-3, D-4, D-7), the
  PIN_DRIVE message in link v4 (D-6, D-11), the refusal Detail (D-16), the
  real-clock signal of `bus.spi` (D-21) and the `link.aux` warning (D-23). None
  bumps a version, as long as core v15 and link v4 are unreleased.
  P3's plan agrees the message's exact bytes with the orchestrator (D-25). Any
  other wire change, and any change to a safety rule, needs the user's approval
  first.
- **`auto` never changes today's level** at a real clock up to half that
  level's rating (D-9, D-21). A test that expects a fixed level at such a clock
  keeps passing unchanged.
- **No bench or HIL run before P5** (D-19). P2 and P3 name the bare-board
  checks they skipped in their PRs, and P5 runs them.
- **No release** between the merges of #355 and P3 (D-11).

## Facts to check

- P1: the STM32 ratings and the F411's compensation footnote against the
  datasheets' own pages (the F411 table was read from extracted text); the
  H723's limits on PC13 to PC15; the ESP32-S3 drive levels in its technical
  reference manual.
- P2: what the H723 compensation cell needs before it is enabled, in RM0468.
  ST's forum says the CSI clock and the SYSCFG clock; a planned manual update
  also ties a bit of that register to supplies below 2.5 V.
- P3: the F411 compensation cell in RM0383.
- The RP2350's drive and slew values, only when it becomes a target. They
  show here that one level can map to two controls.

## Gate

- `ci:full` on P2 and P3.
- P1 and P3 record both F411 bootloader images' sizes.
- **One full local run per phase** (D-26): `validate.py affected` runs in full once,
  before the PR's first push for review. After the review's fixes, only the checks
  closest to each fix run locally. CI runs the rest before the merge.

## Bench

All of it is in P5, on the shared bench under
[docs/bench.md](../../docs/bench.md), with the user's approval before pins are
driven or a harness is changed.

## Related initiatives

- [Aux controller](../aux_controller/workflow.md): Phase 11 is the base.
  Phase 12's captures run with `auto` unless its plan says otherwise. P3 and
  Phase 12 both touch the link session.
- [Code duplication](../code_duplication/workflow.md): X5 (the STM32
  platform) reworks the drivers P2 and P3 change, and X6 the GUI. Expect
  conflicts with whichever lands second.
- [IMU I2C](../imu_i2c/workflow.md): it shares `bus.i2c`, whose recovery P2
  changes.
- [HIL automation](../hil_automation/workflow.md): the fixture is not needed.
