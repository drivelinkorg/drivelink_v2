# Simulation — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status simulation` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow. SIM2 adds the
implementation phases.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| SIM0 | Goals, audit method, decisions, preliminary roadmap |  | 3 | 8 | merged | [#538](https://github.com/drivelinkorg/drivelink_v2/pull/538) |
| SIM1a | Audit: hardware tests, history and baselines | SIM0 | 6 | 9 | merged | [#539](https://github.com/drivelinkorg/drivelink_v2/pull/539) |
| SIM1b | Audit: simulation architecture and parity | SIM0 | 6 | 8 | merged | [#540](https://github.com/drivelinkorg/drivelink_v2/pull/540) |
| SIM1c | Audit: external tools and trials | SIM0 | 8 | 7 | merged | [#541](https://github.com/drivelinkorg/drivelink_v2/pull/541) |
| SIM1d | Audit report, findings settled with the user | SIM1a, SIM1b, SIM1c | 6 | 10 | merged | [#547](https://github.com/drivelinkorg/drivelink_v2/pull/547) |
| SIM2 | Implementation plan | SIM1d | 6 | 10 | in progress | |
