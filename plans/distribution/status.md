# Distribution — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) · [Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and [workflow.md](workflow.md). A phase's progress, validation
results and handoff live in its PR description, and `python tools/phases.py status distribution` derives its state from
that PR.

States: planned, in progress, paused, merged. D and I are the difficulty and importance ratings (1–10) of the agent
workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| DU0 | Audit, decisions, design and roadmap |  | 6 | 10 | in progress | [#608](https://github.com/drivelinkorg/drivelink_v2/pull/608) |
| DU1 | Trials: USB driver, QEMU download mode, v0.3.2 over OTA, downgrade, winget | DU0 | 5 | 8 | planned | |
| DU2 | Main versions, package record, packages for all controllers | DU0 | 6 | 9 | planned | |
| DU3 | Signed index, daily Main channel, apt suites | DU2 | 7 | 9 | planned | |
| DU4 | Update library and CLI: find, download, check, install over OTA | DU2 | 7 | 10 | planned | |
| DU5 | Updating devices of older core versions | DU1 | 6 | 9 | planned | |
| DU6 | Cable flashing of the ESP32-S3 | DU1, DU4 | 7 | 9 | planned | |
| DU7 | Cable flashing of the STM32 boards | DU1, DU2, DU4 | 8 | 9 | planned | |
| DU8 | Cable flashing through the agent | DU5, DU6, DU7 | 8 | 7 | planned | |
| DU9a | Firmware page: versions, updates, backup | DU3, DU4, DU5 | 7 | 9 | planned | |
| DU9b | Firmware page: new boards and recovery | DU6, DU7, DU8, DU9a | 6 | 8 | planned | |
| DU10 | App updates on Windows and Ubuntu | DU3, DU4 | 7 | 9 | planned | |
| DU11 | winget and code signing | DU1, DU10 | 4 | 6 | planned | |
| DU12 | Hardware acceptance | DU8, DU9b, DU10 | 6 | 10 | planned | |
| DU13 | Bench tools on the new code | DU12 | 5 | 4 | planned | |
| DU14 | Assigned USB IDs, STM32 firmware published | DU3, DU7 | 3 | 8 | planned | |
