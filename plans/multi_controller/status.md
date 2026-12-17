# Multi-controller support — Status

**Finished.** Every phase has merged. The `/multi-phase` skill it ran on is retired;
new work follows the [agent workflow](../../docs/agent-workflow.md). This
folder is kept as the record.

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Planning aid](planning.md). Each phase is a PR into `main` from
`multi_controller-phase-<id>`, branched from `main` (the M4 sub-phases went
into the short-lived `multi_controller-v13`, D-56).

This file is the phase table only. A phase's plan, validation results and
handoff live in its PR description. Notes for a later phase go in that
phase's section of the [roadmap](roadmap.md). Handoffs and notes written
before 2026-12-14 are frozen in [handoffs.md](handoffs.md).

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase, each with its own ratings. Change a
row only when the state changes (in the phase PR, or when the next phase
finds it merged); put the PR link in the row when the draft PR opens.

Ratings (1–10) are planning estimates, to choose the agent and model for a
phase. The phase's planning stage re-rates it.
- **Difficulty (D):** how hard it is to get right: reasoning depth, how
  subtle the failure modes are (concurrency, real time, wire layout, power
  loss), how much is new to the repo, and whether bugs can only be found on
  hardware without a debugger. Mechanical work rates low.
- **Importance (I):** what rides on it: how many later phases build on it,
  and the cost of a mistake that ships (safety, the wire, a bricked board,
  a rewrite).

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
| M9 | H723 bootloader and OTA | 8 | 8 | merged | |
| M9a | Bootloader, shared update library and OTA backend ([plan](phase-m9a.md)) | 9 | 9 | merged | [#278](https://github.com/drivelinkorg/drivelink_v2/pull/278) |
| M9b | Packaging, `bench_fw.py` and the runner over OTA ([plan](phase-m9b.md)) | 6 | 7 | merged | [#284](https://github.com/drivelinkorg/drivelink_v2/pull/284) |
| M9c | Fixture-driven H723 recovery cases: NRST and loader LED on the RP2350 ([plan](phase-m9c.md)) | 6 | 6 | merged | [#290](https://github.com/drivelinkorg/drivelink_v2/pull/290) |
| M10 | STM32 TIM drivers and types on the H723 | 7 | 9 | merged | |
| M10a | TIM driver, pin types and bare qualification ([plan](phase-m10a.md)) | 7 | 9 | merged | [#294](https://github.com/drivelinkorg/drivelink_v2/pull/294) |
| M10b | H723 fixture harness: Fixture Protocol v4, measured outputs and encoder ([plan](phase-m10b.md)) | 6 | 7 | merged | [#298](https://github.com/drivelinkorg/drivelink_v2/pull/298) |
| M11 | H723 buses: I2C and SPI drivers, `bus.i2c`, `imu.bno055`, `bus.spi`, `link.aux` ([plan](phase-m11.md)) | 8 | 7 | merged | [#302](https://github.com/drivelinkorg/drivelink_v2/pull/302) |
| M12 | Host allocation solver and `config plan` ([plan](phase-m12a.md)) | 9 | 9 | merged | [#249](https://github.com/drivelinkorg/drivelink_v2/pull/249), [#250](https://github.com/drivelinkorg/drivelink_v2/pull/250), [#251](https://github.com/drivelinkorg/drivelink_v2/pull/251) |
| M12a | Planning metadata and SDK model ([checklist](phase-m12a.md)) | 7 | 9 | merged | [#249](https://github.com/drivelinkorg/drivelink_v2/pull/249) |
| M12b | Hybrid allocation solver and diagnostics ([checklist](phase-m12b.md)) | 9 | 9 | merged | [#250](https://github.com/drivelinkorg/drivelink_v2/pull/250) |
| M12c | `config plan`, configuration integration and guide ([checklist](phase-m12c.md)) | 7 | 8 | merged | [#251](https://github.com/drivelinkorg/drivelink_v2/pull/251) |
| M13 | GUI pin pickers and auto-assign ([checklist](phase-m13.md)) | 7 | 5 | merged | [#253](https://github.com/drivelinkorg/drivelink_v2/pull/253) |
| M14 | H723 UART host link, chosen by a saved setting ([plan](phase-m14.md)) | 6 | 5 | merged | [#303](https://github.com/drivelinkorg/drivelink_v2/pull/303) |
