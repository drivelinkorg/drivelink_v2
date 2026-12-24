---
name: Auxiliary controller
prefix: ""
branch_prefix: aux_controller
base: main
roadmap: implementation.md
state: active
---

# Auxiliary controller — Workflow

Phases run with `/phase aux_controller [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what the aux controller adds. Phases 0–8 went through the retired
`aux_controller` feature branch, promoted into `main` on 2026-12-10; from
Phase 9 on, phases branch from `main` and PR into it.

The STM32F411 (a WeAct Black Pill F411CEU6) is on the bench since
2026-12-18. Phase 12 still waits for the RP2350 fixture's Phase E: start it
only when the user says the fixture is on hand.

## Read

- The phase's section of [implementation.md](implementation.md) (this
  initiative's roadmap), with its Notes from earlier phases.
- [decisions.md](decisions.md) from 2026-12-17 on. Earlier decisions are in
  [design.md](design.md) and the scopes in implementation.md.
- [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md) and the
  [common README](../../aux_controller/common/README.md).

## Extra rules

- The core version is bumped once, in Phase 10b1, to the next number at that
  time (v15 as of 2026-12-21); Phase 11 changes the same unreleased family
  without another bump.
- Phase 10b1's aux-update core family is a wire change, agreed on 2026-12-22
  (D-35).
  Aux link v4 (Phase 10a) was agreed while planning 10a (D-27).

## Facts to check

For the F411, check what the phase relies on against the datasheet,
RM0383 and AN2606 (ROM bootloader pins and I2C address), and say in the
plan what was checked.

## Gate

Rows for the [checks before a PR](../../docs/development.md#checks-before-a-pr)
table:

| What changes | Checks to iterate with besides `gen` and `native` |
|---|---|
| `aux_controller/common/`, `aux_controller/bootloader/`, the aux link in `protocol/` | `aux-native` (plus the `protocol/` row for `protocol/`) |
| `aux_controller/runtime/` (from Phase 9b) | `aux-native` for its pure parts, `aux-s3`, and `aux-f411` from 9c |
| `aux_controller/targets/esp32s3/` | `aux-s3` |
| `aux_controller/targets/stm32f411/`, its toolchain or `vendor/` sources | `aux-f411` |

- Pure logic gets native tests; the transport conformance suite grows with
  the code it covers. New pure sources join the native test build.
- Every aux check's inputs include `protocol/` and the shared libraries it
  builds from `firmware/components/`.
- `ci:full` and one local Windows run for a phase that adds or changes a
  check or a toolchain: Phase 9a (`aux-f411` and the Arm toolchain) and
  Phases 10a, 10b1 and 11 (the `aux-f411` build and `tools/version.py`; the
  core version).

## Bench

- Phases 9a–9d, 10a and 11 need their bench checks before the PR is ready,
  run as Part 2 with `/bench-run` on the bench PC (D-9); Phase 12 needs its
  fixture gate. Phase 10b1 runs its bench checks as Part 2.
- The F411 bench main is the WeAct H723 with its M11 aux harness (D-5).
  The F411 is flashed over the ROM USB DFU with `bench_fw.py f411` (from
  9a) and reports on its USB CDC console.
- A deferred check names a later phase or an equipment-dependent follow-up.

## Related initiatives

- HIL automation Phase E provides Phase 12's RP2350 fixture. An aux phase
  that changes what it assumes edits the
  [HIL roadmap](../hil_automation/roadmap.md).
- HIL phases also PR into `main`: expect conflicts in `host/test/aux_*`,
  `tools/validate.py` and `docs/bench.md`.
- [Code duplication](../code_duplication/workflow.md): its `dup` gate runs
  on aux PRs, and its reduction phases may touch `aux_controller/` and
  `firmware/platforms/`. Expect conflicts in `tools/dup/baseline.yaml`;
  resolve them by rerunning `python tools/dup.py update`, never by hand.
