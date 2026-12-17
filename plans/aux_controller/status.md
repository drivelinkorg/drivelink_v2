# Auxiliary controller — Status

[Design](design.md) · [Implementation plan](implementation.md). Phases 0–8
went into the retired `aux_controller` feature branch, promoted into `main`
on 2026-12-10. Phases 9–12 wait for the STM32F411; each will be a PR into
`main` from `aux_controller-phase-<N>`, branched from `main`.

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md); [implementation.md](implementation.md) is this
initiative's roadmap. A phase's plan is in `phase-<id>.md`; its progress,
validation results and handoff live in its PR description, and
`python tools/phases.py status aux_controller` derives its state from that
PR. Handoffs and notes written before 2026-12-14 are frozen in
[handoffs.md](handoffs.md); the notes there for Phases 9–12 are copied into
their implementation.md sections.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow; rows merged before
2026-12-17 carry no ratings or dependencies.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| 0 | Path-filtered CI for aux PRs | | | | merged | [#151](https://github.com/taruntom1/drivelink_v2/pull/151) |
| 1 | Link protocol library | | | | merged | [#152](https://github.com/taruntom1/drivelink_v2/pull/152) |
| 2 | Transport spike (SPI and I2C) | | | | merged | [#155](https://github.com/taruntom1/drivelink_v2/pull/155) |
| 3 | Core hook and shared logic | | | | merged | [#156](https://github.com/taruntom1/drivelink_v2/pull/156), review follow-up [#157](https://github.com/taruntom1/drivelink_v2/pull/157) |
| 4a | Aux firmware common: config and channels | | | | merged | [#158](https://github.com/taruntom1/drivelink_v2/pull/158) |
| 4b | Aux firmware common: link slave | | | | merged | [#159](https://github.com/taruntom1/drivelink_v2/pull/159) |
| 5a | DriveLink bus API, link.aux node and bus.sim | | | | merged | [#160](https://github.com/taruntom1/drivelink_v2/pull/160) |
| 5b | Aux raw-I/O types and vdev | | | | merged | [#163](https://github.com/taruntom1/drivelink_v2/pull/163) |
| 5c | SPI and I2C buses on the device | | | | merged | [#165](https://github.com/taruntom1/drivelink_v2/pull/165) |
| 6 | ESP32-S3 aux target | | | | merged | [#167](https://github.com/taruntom1/drivelink_v2/pull/167), review follow-up [#168](https://github.com/taruntom1/drivelink_v2/pull/168) |
| 7 | Two-devkit HIL (first bring-up) | | | | merged | [#185](https://github.com/taruntom1/drivelink_v2/pull/185) |
| 8a | Closed-loop wire codecs | | | | merged | [#188](https://github.com/taruntom1/drivelink_v2/pull/188) |
| 8b | Closed-loop aux runtime and S3 timing | | | | merged | [#190](https://github.com/taruntom1/drivelink_v2/pull/190) |
| 8c | DriveLink and host integration | | | | merged | [#193](https://github.com/taruntom1/drivelink_v2/pull/193) |
| 8c follow-up | Review fixes and disarmed stack checks | | | | merged | [#197](https://github.com/taruntom1/drivelink_v2/pull/197) |
| 9 | STM32F411 target | 8c | 8 | 8 | paused (no F411 yet) | |
| 10 | Aux bootloader and updates (the next core version) | 9 | 8 | 9 | paused (no F411 yet) | |
| 11 | ROM recovery | 10 | 7 | 7 | paused (no F411 yet) | |
| 12 | Three-microcontroller HIL and powered closed-loop acceptance | 11, hil_automation:E | 7 | 8 | paused (no F411 or RP2350 yet) | |
| Promote | `aux_controller` → `main`, early, after Phase 8 | | | | merged | [#221](https://github.com/drivelinkorg/drivelink_v2/pull/221) |
