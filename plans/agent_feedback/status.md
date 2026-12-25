# Agent feedback — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status agent_feedback` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| AF0 | Design, decisions, roadmap and status |  | 2 | 7 | merged | [#398](https://github.com/drivelinkorg/drivelink_v2/pull/398) |
| AF1 | The feedback command | AF0 | 5 | 8 | merged | [#400](https://github.com/drivelinkorg/drivelink_v2/pull/400) |
| AF2 | Rules for agents | AF1 | 3 | 8 | merged | [#406](https://github.com/drivelinkorg/drivelink_v2/pull/406) |
| AF3 | Triage skill and the harvest | AF1 | 4 | 6 | merged | [#414](https://github.com/drivelinkorg/drivelink_v2/pull/414) |
| AF4 | Summary issue | AF1 | 3 | 4 | in progress | |
| AF5 | Review after four weeks | AF2, AF3, AF4 | 3 | 5 | planned | |
