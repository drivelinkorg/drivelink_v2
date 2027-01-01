# Hardware tests — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md) · [Audit](README.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status hw_tests` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| T0 | Audit, design, decisions, roadmap and status |  | 5 | 8 | merged | [#514](https://github.com/drivelinkorg/drivelink_v2/pull/514) |
| T1 | Lock fix and bench rules | T0 | 3 | 8 | merged | [#515](https://github.com/drivelinkorg/drivelink_v2/pull/515) |
| T2 | Causes of the unstable cases | T0 | 5 | 6 | merged | [#516](https://github.com/drivelinkorg/drivelink_v2/pull/516) |
| T3 | ST-Link: probe by chip ID, F411 flash, rescue, dump | T0 | 6 | 8 | merged | [#520](https://github.com/drivelinkorg/drivelink_v2/pull/520) |
| T4 | Board adapter, capabilities, coverage ledger | T2 | 7 | 9 | merged | [#529](https://github.com/drivelinkorg/drivelink_v2/pull/529) |
| T5 | Safety cases on the H723, OTA on the S3 | T4 | 6 | 10 | merged | [#535](https://github.com/drivelinkorg/drivelink_v2/pull/535) |
| T6 | Names, list, events; the scheduled bench removed | T4, T5 | 6 | 8 | merged | [#536](https://github.com/drivelinkorg/drivelink_v2/pull/536) |
| T7 | VS Code extension | T6 | 6 | 7 | merged | [#557](https://github.com/drivelinkorg/drivelink_v2/pull/557) |
| T8 | Shared cases on both mains, test depth | T5, T6 | 6 | 7 | merged | [#556](https://github.com/drivelinkorg/drivelink_v2/pull/556) |
| T9a | Harness entries, wiring confirmation, fixture pin plan | T6 | 6 | 9 | merged | [#559](https://github.com/drivelinkorg/drivelink_v2/pull/559) |
| T9b1 | Pairs in the runner: two boards in one run | T3, T9a | 7 | 9 | in progress | |
| T9b2 | Pairs in the runner: the traffic cases, the S3 aux | T9b1 | 6 | 8 | planned | |
| T10a | Selection by case for the unwired cases of both mains | T6 | 6 | 9 | merged | [#555](https://github.com/drivelinkorg/drivelink_v2/pull/555) |
| T10b | Selection for wired pairs, evidence pruning | T8, T9b2, T10a | 4 | 5 | planned | |
| T11 | Bench actions and the other aux cases | T9b2 | 7 | 8 | planned | |
| T12 | S3 main pairs, powered path, end of the old aux script | T11, static_analysis:Q8 | 6 | 6 | planned | |
| T13a | The other bench programs | T11 | 4 | 5 | planned | |
| T13b | Attended and loader checks | T5, T11 | 5 | 6 | planned | |
| T14 | One fixture suite for both mains, parallel trial | T8 | 6 | 6 | planned | |
| T15 | The fixture holds aux lines | T11 | 6 | 6 | planned | |
| T17 | Captured cutoff timing at the aux pins | T15 | 5 | 6 | planned | |
| T18 | Powered aux acceptance | T12 | 5 | 8 | planned | |
| T19 | Debugging the STM32 boards from VS Code | T3 | 3 | 4 | planned | |
| T20 | Panel: Python and vdev tests | T7 | 5 | 4 | merged | [#570](https://github.com/drivelinkorg/drivelink_v2/pull/570) |
| T21 | Panel: C++ tests | T20 | 6 | 4 | planned | |
