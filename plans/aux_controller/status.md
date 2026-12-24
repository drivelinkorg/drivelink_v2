# Auxiliary controller — Status

[Design](design.md) · [Implementation plan](implementation.md). Phases 0–8
went into the retired `aux_controller` feature branch, promoted into `main`
on 2026-12-10. From Phase 9 on, each phase or sub-phase is a PR into
`main` from `aux_controller-phase-<id>`, branched from `main`. The F411 is
on the bench since 2026-12-18; Phase 9 is split into 9a–9d (D-7).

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
| 9a | STM32 platform for the F4, USB CDC and DFU shared, F411 skeleton and `aux-f411` ([plan](phase-9a.md)) | 8c | 6 | 8 | merged | [#312](https://github.com/drivelinkorg/drivelink_v2/pull/312) |
| 9b | Shared aux runtime and seam Hal, S3 aux moved onto them, H723 closed-loop bench cases ([plan](phase-9b.md)) | 8c | 6 | 7 | merged | [#313](https://github.com/drivelinkorg/drivelink_v2/pull/313) |
| 9c | F411 board data, STM32 runtime adapters and SPI2 slave link ([plan](phase-9c.md)) | 9a, 9b | 8 | 8 | merged | [#331](https://github.com/drivelinkorg/drivelink_v2/pull/331) |
| 9d | F411 I2C2 slave, I2C images, two aux on one I2C bus ([plan](phase-9d.md)) | 9c | 8 | 7 | merged | [#334](https://github.com/drivelinkorg/drivelink_v2/pull/334) |
| 10a | F411 aux bootloader, layout and aux link v4 update messages ([plan](phase-10a.md)) | 9d | 8 | 9 | merged | [#352](https://github.com/drivelinkorg/drivelink_v2/pull/352), [#338](https://github.com/drivelinkorg/drivelink_v2/pull/338) |
| 10b1 | Aux updates from the host: core v15 family, in-loop update driver, library, CLI, vdev ([plan](phase-10b1.md)) | 10a | 8 | 9 | in progress | |
| 10b2 | Aux updates in the GUI: update card and dialog on a new page ([plan](phase-10b2.md)) | 10b1 | 5 | 6 | in progress | |
| 10b3 | The GUI's Aux controllers page: status, settings, channels ([plan](phase-10b3.md)) | 10b2 | 5 | 5 | in progress | |
| 11 | ROM recovery ([plan](phase-11.md)) | 10b1 | 8 | 7 | in progress | |
| 12 | Three-microcontroller HIL and powered closed-loop acceptance | 11, hil_automation:E | 7 | 8 | paused (no RP2350 fixture yet) | |
| Promote | `aux_controller` → `main`, early, after Phase 8 | | | | merged | [#221](https://github.com/drivelinkorg/drivelink_v2/pull/221) |
