# Engineering Handbook — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's plan is in `phase-<id>.md`; its
progress, validation results and handoff live in its PR description, and
`python tools/phases.py status handbook` derives its state from that PR.
Each phase branches `handbook-phase-<id>` from `main`.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| E0 | Design, decisions, roadmap and status |  | 3 | 8 | merged | [#336](https://github.com/drivelinkorg/drivelink_v2/pull/336) |
| E1 | Agent-doc checks, index and access rule | E0 | 4 | 8 | merged | [#337](https://github.com/drivelinkorg/drivelink_v2/pull/337) |
| E2 | Decision logs, qualified IDs and the index | E1 | 5 | 7 | merged | [#340](https://github.com/drivelinkorg/drivelink_v2/pull/340) |
| E3 | Generated settings and platform references | E0 | 6 | 8 | merged | [#341](https://github.com/drivelinkorg/drivelink_v2/pull/341) |
| E4 | Handbook tooling and CI | E3 | 6 | 7 | merged | [#343](https://github.com/drivelinkorg/drivelink_v2/pull/343) |
| E5 | Handbook skeleton (guide) | E3, E4 | 6 | 9 | merged | [#344](https://github.com/drivelinkorg/drivelink_v2/pull/344) |
| E6a | Agent docs cleanup: firmware | E2 | 5 | 7 | merged | [#345](https://github.com/drivelinkorg/drivelink_v2/pull/345) |
| E6b | Agent docs cleanup: STM32, aux controller, fixture | E2 | 5 | 6 | merged | [#349](https://github.com/drivelinkorg/drivelink_v2/pull/349) |
| E6c | Agent docs cleanup: protocol specs, protocol, hwcaps | E2 | 6 | 8 | merged | [#346](https://github.com/drivelinkorg/drivelink_v2/pull/346) |
| E6d | Agent docs cleanup: host | E2 | 5 | 6 | merged | [#348](https://github.com/drivelinkorg/drivelink_v2/pull/348) |
| E6e | Agent docs cleanup: workflow and development docs | E2 | 5 | 7 | merged | [#347](https://github.com/drivelinkorg/drivelink_v2/pull/347) |
| E7a | Handbook: overview (guide) | E5 | 5 | 9 | merged | [#361](https://github.com/drivelinkorg/drivelink_v2/pull/361) |
| E7b | Handbook: firmware (guide) | E5, E6a | 7 | 8 | merged | [#364](https://github.com/drivelinkorg/drivelink_v2/pull/364) |
| E7c | Handbook: platforms (guide) | E5, E6a, E6b | 6 | 7 | merged | [#365](https://github.com/drivelinkorg/drivelink_v2/pull/365) |
| E7d | Handbook: communication (guide) | E5, E6c | 6 | 7 | merged | [#367](https://github.com/drivelinkorg/drivelink_v2/pull/367) |
| E7e | Handbook: configuration (guide) | E5, E6a, E6c | 6 | 8 | merged | [#368](https://github.com/drivelinkorg/drivelink_v2/pull/368) |
| E7f | Handbook: safety and diagnostics (guide) | E5, E6a, E6c | 7 | 9 | merged | [#366](https://github.com/drivelinkorg/drivelink_v2/pull/366) |
| E7g | Handbook: host software (guide) | E5, E6d | 5 | 6 | merged | [#369](https://github.com/drivelinkorg/drivelink_v2/pull/369) |
| E7h | Handbook: testing and delivery (guide) | E5, E6e | 5 | 6 | merged | [#370](https://github.com/drivelinkorg/drivelink_v2/pull/370) |
| E8 | Handbook: decisions (guide) | E2, E5 | 5 | 7 | merged | [#371](https://github.com/drivelinkorg/drivelink_v2/pull/371) |
| E9 | Completion audit (guide) | E1, E2, E3, E4, E5, E6a, E6b, E6c, E6d, E6e, E7a, E7b, E7c, E7d, E7e, E7f, E7g, E7h, E8 | 5 | 7 | in progress | |
