# Code duplication — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's plan is in `phase-<id>.md`; its
progress, validation results and handoff live in its PR description, and
`python tools/phases.py status code_duplication` derives its state from
that PR. Each phase branches `code_duplication-phase-<id>` from `main`.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow. The reduction phases
X2 to X9b were agreed while planning X2 (D-32); their areas are in the
[roadmap](roadmap.md).

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| Plan | Design, decisions, roadmap and status |  | 2 | 6 | merged | [#308](https://github.com/drivelinkorg/drivelink_v2/pull/308) |
| X1a | jscpd, the `dup` PR gate and its baseline, reports ([plan](phase-x1a.md)) | Plan | 6 | 9 | merged | [#309](https://github.com/drivelinkorg/drivelink_v2/pull/309) |
| X1b | Nightly and deep runs, tracking issue, MCP, adapted skills ([plan](phase-x1b.md)) | X1a | 5 | 6 | merged | [#310](https://github.com/drivelinkorg/drivelink_v2/pull/310) |
| X2 | Host wire and library: `protocol/`, `libdrivelink`, `agent` ([plan](phase-x2.md)) | X1b | 5 | 6 | merged | [#316](https://github.com/drivelinkorg/drivelink_v2/pull/316) |
| X3 | Firmware components ([plan](phase-x3.md)) | X1b | 6 | 7 | merged | [#317](https://github.com/drivelinkorg/drivelink_v2/pull/317) |
| X4 | Board seams: `core_os`, `esp_idf`, `esp32s3`, `aux_controller` ([plan](phase-x4.md)) | X1b, aux_controller:9c | 7 | 8 | merged | [#332](https://github.com/drivelinkorg/drivelink_v2/pull/332) |
| X5 | STM32 platform, the H723 target, the I2C masters and the aux link decoders ([plan](phase-x5.md)) | X4 | 6 | 6 | merged | [#482](https://github.com/drivelinkorg/drivelink_v2/pull/482) |
| X6 | GUI, its tests included ([plan](phase-x6.md)) | X1b | 5 | 5 | merged | [#325](https://github.com/drivelinkorg/drivelink_v2/pull/325) |
| X7 | Host tools, generators, the guide's entries ([plan](phase-x7.md)) | X2 | 5 | 5 | merged | [#326](https://github.com/drivelinkorg/drivelink_v2/pull/326) |
| X8 | HIL fixture ([plan](phase-x8.md)) | X1b | 5 | 5 | merged | [#481](https://github.com/drivelinkorg/drivelink_v2/pull/481) |
| X9a | Firmware and aux tests ([plan](phase-x9a.md)) | X3, X4 | 5 | 5 | merged | [#465](https://github.com/drivelinkorg/drivelink_v2/pull/465) |
| X9b | Host and tool tests; the gate refuses `existing` ([plan](phase-x9b.md)) | X2, X3, X4, X5, X6, X7, X8, X9a | 5 | 5 | in progress | |
