# Workspace portability — Status

**Finished.** Every phase has merged. New work follows the
[agent workflow](../../docs/agent-workflow.md). This folder is kept as the
record.

[Design](design.md) · [Roadmap](roadmap.md). Issue
[#110](https://github.com/drivelinkorg/drivelink_v2/issues/110). Each phase
is a PR into `main` from `workspace_portability-phase-<id>`, branched from
`main`. P1 branches from `workspace_portability`, so this plan reaches
`main` with P1's PR. An AI agent implements every phase: P1 to P3 in cloud
sessions, P4 on Tarun's PC once they are all merged. Each PR gets an
independent agent review, and the agent merges it once CI passes.

This file is the phase table only. A phase's plan, validation results and
handoff live in its PR description. Notes for a later phase go in that
phase's section of the [roadmap](roadmap.md).

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase. Change a row only when the state
changes; put the PR link in the row when the draft PR opens.

| Phase | Scope | State | PR |
|---|---|---|---|
| Plan | Design, roadmap and status on branch `workspace_portability`; reaches `main` with P1's PR | merged | [#283](https://github.com/drivelinkorg/drivelink_v2/pull/283) |
| P1 | Toolchain locations, local file and the doctor | merged | [#283](https://github.com/drivelinkorg/drivelink_v2/pull/283) |
| P2 | `auto` ports, VS Code tasks and launch, symlink and bench checks | merged | [#285](https://github.com/drivelinkorg/drivelink_v2/pull/285) |
| P3 | Setup guide, version files and the fresh-setup CI job | merged | [#286](https://github.com/drivelinkorg/drivelink_v2/pull/286) |
| P4 | Last, on Tarun's PC after P1 to P3 merge: his local file, ESP-IDF workarounds out of the code, JTAG, every deferred local run and the bench | merged | [#289](https://github.com/drivelinkorg/drivelink_v2/pull/289) |
