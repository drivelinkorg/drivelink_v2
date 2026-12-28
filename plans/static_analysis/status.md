# Static analysis — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's progress, validation results and
handoff live in its PR description, and
`python tools/phases.py status static_analysis` derives its state from that PR.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| Q0 | Design, decisions, roadmap and status |  | 3 | 7 | merged | [#471](https://github.com/drivelinkorg/drivelink_v2/pull/471) |
| Q1 | Lint of Python, shell and workflows; no duplication upload | Q0 | 4 | 6 | merged | [#473](https://github.com/drivelinkorg/drivelink_v2/pull/473) |
| Q2a | One warning policy for all C++; `[[nodiscard]]` | Q0 | 5 | 8 | merged | [#475](https://github.com/drivelinkorg/drivelink_v2/pull/475) |
| Q2b | The stack-frame limit on every microcontroller build | Q2a | 6 | 8 | merged | [#495](https://github.com/drivelinkorg/drivelink_v2/pull/495) |
| Q3 | Nightly sanitizers | Q0 | 4 | 7 | merged | [#496](https://github.com/drivelinkorg/drivelink_v2/pull/496) |
| Q4 | Firmware layers and banned calls | Q0 | 7 | 9 | merged | [#474](https://github.com/drivelinkorg/drivelink_v2/pull/474) |
| Q5a | clang-tidy: firmware, aux and shared libraries | Q2a, Q4 | 5 | 7 | merged | [#500](https://github.com/drivelinkorg/drivelink_v2/pull/500) |
| Q5b | clang-tidy: everything under `host/`, ROS included | Q5a | 5 | 6 | merged | [#505](https://github.com/drivelinkorg/drivelink_v2/pull/505) |
| Q6a | CodeQL; qmllint for the style module | Q1 | 5 | 5 | merged | [#499](https://github.com/drivelinkorg/drivelink_v2/pull/499) |
| Q6b | Size and stack trend | Q2b | 4 | 4 | merged | [#501](https://github.com/drivelinkorg/drivelink_v2/pull/501) |
| Q7a | Splits in the CLI and vdev | Q5b | 4 | 5 | merged | [#507](https://github.com/drivelinkorg/drivelink_v2/pull/507) |
| Q7b | Splits in the host library | Q5b | 6 | 6 | merged | [#510](https://github.com/drivelinkorg/drivelink_v2/pull/510) |
| Q7c | Splits in the firmware and `hwcaps` | Q5a, Q2b | 6 | 8 | in progress | |
| Q7d | Splits in the ROS packages | Q5b | 3 | 5 | merged | [#523](https://github.com/drivelinkorg/drivelink_v2/pull/523) |
| Q7e | Splits in the GUI | Q5b, Q7a | 6 | 6 | merged | [#524](https://github.com/drivelinkorg/drivelink_v2/pull/524) |
| Q8 | Bench run of the changed firmware | Q2b, Q3, Q4, Q5b, Q6a, Q6b, Q7a, Q7b, Q7c, Q7d, Q7e, hw_tests:T8, hw_tests:T11 | 5 | 9 | planned | |
