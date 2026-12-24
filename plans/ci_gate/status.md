# CI gate — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status ci_gate` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| G0 | Design, decisions, roadmap and status |  | 2 | 7 | merged | [#393](https://github.com/drivelinkorg/drivelink_v2/pull/393) |
| G1 | Rules, `quick`, single tests and the tool tests | G0 | 5 | 9 | merged | [#394](https://github.com/drivelinkorg/drivelink_v2/pull/394) |
| G2 | Reliable Windows host tests | G0 | 7 | 9 | merged | [#395](https://github.com/drivelinkorg/drivelink_v2/pull/395) |
| G3 | Draft and ready CI, shorter runs, red `main` | G1, G2 | 5 | 7 | merged | [#408](https://github.com/drivelinkorg/drivelink_v2/pull/408) |
| G4 | Cloud sessions | G1 | 5 | 6 | in progress | |
