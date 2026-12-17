# HIL automation — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md).
Phases A1–B1 reached `main` through the retired `hil_automation` branch on
2026-12-10. From C1 on, each phase is a PR into `main` from
`hil_automation-phase-<id>`, branched from `main`.

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's plan is in `phase-<id>.md`; its
progress, validation results and handoff live in its PR description, and
`python tools/phases.py status hil_automation` derives its state from that
PR. Notes for a later phase go in that phase's section of the
[roadmap](roadmap.md). Handoffs and notes written before 2026-12-14 are
frozen in [handoffs.md](handoffs.md).

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow; rows merged before
2026-12-17 carry no ratings or dependencies.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| Plan | Design, roadmap and status | | | | merged | [#200](https://github.com/taruntom1/drivelink_v2/pull/200) |
| A1 | Bench library ([plan](phase-a1.md)) | | | | merged | [#201](https://github.com/taruntom1/drivelink_v2/pull/201) |
| A2 | pytest harness, inventory and lock ([plan](phase-a2.md)) | | | | merged | [#202](https://github.com/taruntom1/drivelink_v2/pull/202) |
| A3 | Runner, evidence, stack gate, safety rule text ([plan](phase-a3.md)) | | | | merged | [#204](https://github.com/taruntom1/drivelink_v2/pull/204) |
| A4 | Conformance suite, affected selection ([plan](phase-a4.md)) | | | | merged | [#208](https://github.com/drivelinkorg/drivelink_v2/pull/208) |
| B1 | Nightly and dispatched runs ([plan](phase-b1.md)) | | | | merged | [#209](https://github.com/drivelinkorg/drivelink_v2/pull/209) |
| C1 | Fixture firmware skeleton, protocol, reset lines, harness v1 ([plan](phase-c1.md)) | | | | merged | [#252](https://github.com/drivelinkorg/drivelink_v2/pull/252) |
| C2a | Capture, GPIO, quadrature, Protocol v2, FixtureClient v2 ([plan](phase-c2a.md)) | | | | merged | [#254](https://github.com/drivelinkorg/drivelink_v2/pull/254) |
| C2b | [Harness v1 qualification and live fixture coverage in nightly](phase-c2b.md) | | | | merged | [#255](https://github.com/drivelinkorg/drivelink_v2/pull/255) |
| D | Plant, BNO055 and UART emulators | C2b | 7 | 6 | planned | |
| E | Aux bus tap and fault injection | C2b, aux_controller:7 | 8 | 7 | planned | |
| Promote | `hil_automation` → `aux_controller` (#220), then `main` with the aux promote | | | | merged | [#221](https://github.com/drivelinkorg/drivelink_v2/pull/221) |
