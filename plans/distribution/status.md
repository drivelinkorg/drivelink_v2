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
| DU0 | Audit, decisions, design and roadmap |  | 6 | 10 | merged | [#608](https://github.com/drivelinkorg/drivelink_v2/pull/608) |
| DU1 | Trials: USB driver, QEMU download mode, v0.3.2 over OTA, downgrade, winget | DU0 | 5 | 8 | merged | [#610](https://github.com/drivelinkorg/drivelink_v2/pull/610) |
| DU2 | Main versions, package record, index format, packages for all controllers | DU0 | 6 | 9 | merged | [#611](https://github.com/drivelinkorg/drivelink_v2/pull/611) |
| DU3 | Signed index, daily Main channel, apt suites | DU2 | 7 | 9 | merged | [#617](https://github.com/drivelinkorg/drivelink_v2/pull/617) |
| DU4a | Update library: find, download, check | DU2 | 7 | 10 | merged | [#616](https://github.com/drivelinkorg/drivelink_v2/pull/616) |
| DU4b | Plans, methods, backup and the CLI | DU4a | 7 | 10 | merged | [#624](https://github.com/drivelinkorg/drivelink_v2/pull/624) |
| DU5 | Updating devices of older core versions | DU1 | 7 | 9 | merged | [#615](https://github.com/drivelinkorg/drivelink_v2/pull/615) |
| DU6 | Cable flashing of the ESP32-S3 | DU1, DU4b | 7 | 9 | merged | [#629](https://github.com/drivelinkorg/drivelink_v2/pull/629) |
| DU7a | DFU in the update library: both STM32 chips, fake loader, libusb | DU1, DU4b | 7 | 9 | merged | [#630](https://github.com/drivelinkorg/drivelink_v2/pull/630) |
| DU7b | Boards in DFU in plans and the CLI, kept plan, Windows driver step | DU7a | 6 | 8 | in progress | |
| DU8 | Cable flashing through the agent | DU5, DU6, DU7b | 8 | 7 | planned | |
| DU9a | Firmware page: versions, updates, backup | DU3, DU4b, DU5 | 7 | 9 | merged | [#632](https://github.com/drivelinkorg/drivelink_v2/pull/632) |
| DU9b | Firmware page: new boards and recovery | DU6, DU7b, DU8, DU9a | 6 | 8 | planned | |
| DU9c | Firmware page: local files and restoring | DU9a | 5 | 7 | planned | |
| DU10a | App updates on Windows, and the shared parts | DU3, DU4a | 7 | 9 | merged | [#625](https://github.com/drivelinkorg/drivelink_v2/pull/625) |
| DU10b | App updates on Ubuntu | DU10a | 7 | 7 | in progress | |
| DU11 | winget and code signing | DU1, DU10a | 4 | 6 | planned | |
| DU12 | Hardware acceptance | DU8, DU9b, DU9c, DU10b | 6 | 10 | planned | |
| DU13 | Bench tools on the new code | DU12 | 5 | 4 | planned | |
| DU14 | Assigned USB IDs, STM32 firmware published | DU3, DU7b | 3 | 8 | planned | |
