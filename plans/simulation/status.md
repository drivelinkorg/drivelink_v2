# Simulation — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status simulation` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| SIM0 | Goals, audit method, decisions, preliminary roadmap |  | 3 | 8 | merged | [#538](https://github.com/drivelinkorg/drivelink_v2/pull/538) |
| SIM1a | Audit: hardware tests, history and baselines | SIM0 | 6 | 9 | merged | [#539](https://github.com/drivelinkorg/drivelink_v2/pull/539) |
| SIM1b | Audit: simulation architecture and parity | SIM0 | 6 | 8 | merged | [#540](https://github.com/drivelinkorg/drivelink_v2/pull/540) |
| SIM1c | Audit: external tools and trials | SIM0 | 8 | 7 | merged | [#541](https://github.com/drivelinkorg/drivelink_v2/pull/541) |
| SIM1d | Audit report, findings settled with the user | SIM1a, SIM1b, SIM1c | 6 | 10 | merged | [#547](https://github.com/drivelinkorg/drivelink_v2/pull/547) |
| SIM2 | Implementation plan | SIM1d | 6 | 10 | merged | [#549](https://github.com/drivelinkorg/drivelink_v2/pull/549) |
| SIM3 | Dependable tests, refused scenarios, vdev options and debug entries | SIM2 | 3 | 6 | merged | [#554](https://github.com/drivelinkorg/drivelink_v2/pull/554) |
| SIM4a | The device's `Link` and `CoreLink` in vdev, faults on frames | SIM3 | 8 | 9 | merged | [#564](https://github.com/drivelinkorg/drivelink_v2/pull/564) |
| SIM4b | The device's diagnostics reporter in vdev and native tests | SIM4a | 6 | 7 | merged | [#573](https://github.com/drivelinkorg/drivelink_v2/pull/573) |
| SIM5 | A clock that waits for the loops | SIM4a, SIM7 | 8 | 8 | merged | [#575](https://github.com/drivelinkorg/drivelink_v2/pull/575) |
| SIM6 | Fault catalog, its tool and CI jobs | SIM2 | 6 | 9 | merged | [#553](https://github.com/drivelinkorg/drivelink_v2/pull/553) |
| SIM7 | Motor, encoder and SPI types in vdev, models for both boards | SIM3 | 7 | 7 | merged | [#565](https://github.com/drivelinkorg/drivelink_v2/pull/565) |
| SIM8 | The S3 image in QEMU as a CI job | SIM2 | 5 | 6 | merged | [#552](https://github.com/drivelinkorg/drivelink_v2/pull/552) |
| SIM9 | Proofs for core services, IMU, wire library and catalog | SIM4b, SIM5, SIM6 | 7 | 9 | merged | [#592](https://github.com/drivelinkorg/drivelink_v2/pull/592) |
| SIM10 | New bench rule, reminder, first full bench run on `main` | SIM9, hw_tests:T10a | 6 | 10 | merged | [#594](https://github.com/drivelinkorg/drivelink_v2/pull/594) |
| SIM11 | Proofs for the other portable code | SIM7, SIM10 | 6 | 8 | merged | [#596](https://github.com/drivelinkorg/drivelink_v2/pull/596) |
| SIM12a | An aux layout in the agent and ROS tests | SIM2 | 4 | 6 | merged | [#567](https://github.com/drivelinkorg/drivelink_v2/pull/567) |
| SIM12b | Late, malformed and cut frames, the aux's link task on the PC, proofs for the aux code | SIM11, hw_tests:T10b | 7 | 7 | planned | |
| SIM13 | Hardware rules in the STM32 register models | SIM6 | 6 | 5 | merged | [#568](https://github.com/drivelinkorg/drivelink_v2/pull/568) |
| SIM14 | Renode for the H723's loader, go or no-go | SIM13 | 8 | 5 | in progress | |
| SIM15 | Count again after 30 firmware PRs | SIM11 | 4 | 7 | planned | |
