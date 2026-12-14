# Workspace portability — Status

[Design](design.md) · [Roadmap](roadmap.md). Issue
[#110](https://github.com/drivelinkorg/drivelink_v2/issues/110). Each phase
is a PR into `main` from `workspace_portability-phase-<id>`, branched from
`main`. P1 branches from `workspace_portability`, so this plan reaches
`main` with P1's PR.

This file is the phase table only. A phase's plan, validation results and
handoff live in its PR description. Notes for a later phase go in that
phase's section of the [roadmap](roadmap.md).

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase. Change a row only when the state
changes; put the PR link in the row when the draft PR opens.

| Phase | Scope | State | PR |
|---|---|---|---|
| Plan | Design, roadmap and status on branch `workspace_portability`; reaches `main` with P1's PR | in progress | |
| P1 | Toolchain locations, local file and the doctor | planned | |
| P2 | `auto` ports, VS Code tasks and launch, symlink and bench checks | planned | |
| P3 | Setup guide, version files and the fresh-setup CI job | planned | |
| P4 | On Tarun's PC: his local file, ESP-IDF workarounds out of the code, JTAG, every deferred local run and the bench | planned | |
