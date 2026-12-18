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
and importance ratings (1–10) of the agent workflow. X2's row stands for
the reduction phases until X2's plan commit replaces it with one row per
phase (D-16).

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| Plan | Design, decisions, roadmap and status |  | 2 | 6 | merged | [#308](https://github.com/drivelinkorg/drivelink_v2/pull/308) |
| X1a | jscpd, the `dup` PR gate and its baseline, reports ([plan](phase-x1a.md)) | Plan | 6 | 9 | merged | [#309](https://github.com/drivelinkorg/drivelink_v2/pull/309) |
| X1b | Nightly and deep runs, tracking issue, MCP, adapted skills ([plan](phase-x1b.md)) | X1a | 5 | 6 | merged | [#310](https://github.com/drivelinkorg/drivelink_v2/pull/310) |
| X2 | Reduction phases planned from a deep run, then the first reduction | X1b | 5 | 6 | planned | |
| X3 | Firmware components ([plan](phase-x3.md)) | X1b | 6 | 7 | in progress | |
