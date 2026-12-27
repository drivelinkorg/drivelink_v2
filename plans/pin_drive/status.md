# Pin drive — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status pin_drive` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| P0 | Design, decisions, roadmap and status |  | 2 | 7 | merged | [#362](https://github.com/drivelinkorg/drivelink_v2/pull/362) |
| P1 | Levels, `auto` and the generator | P0 | 4 | 8 | merged | [#380](https://github.com/drivelinkorg/drivelink_v2/pull/380) |
| P2 | Main controllers | P1 | 6 | 8 | merged | [#381](https://github.com/drivelinkorg/drivelink_v2/pull/381) |
| P3 | Aux link and aux controllers | P2 | 7 | 9 | merged | [#382](https://github.com/drivelinkorg/drivelink_v2/pull/382) |
| P4 | Host library and GUI | P3 | 5 | 5 | merged | [#383](https://github.com/drivelinkorg/drivelink_v2/pull/383) |
| P5 | Bench | P1, P2, P3, P4 | 5 | 8 | in progress | |
