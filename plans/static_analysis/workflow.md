---
name: Static analysis
prefix: Q
branch_prefix: static_analysis
base: main
roadmap: roadmap.md
state: active
---

# Static analysis — Workflow

Phases run with `/phase static_analysis [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds.

## Read

- [design.md](design.md): §1, §2 and the sections the phase names.
- Every phase that adds a check: the
  [validator README](../../tools/validation/README.md) and the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).
- Q4: [firmware/CLAUDE.md](../../firmware/CLAUDE.md),
  [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md) and the README of each
  component it moves files between.
- Q8: [docs/bench.md](../../docs/bench.md).

## Extra rules

- **Fix, then block** (D-2). A phase turns a rule into a failure in the PR that
  fixes its last finding. A finding too large for the phase is raised with the
  user; it isn't suppressed.
- **A fix keeps behaviour.** Findings are fixed without changing what the code does
  on the wire, in its timing or in a safety rule. Where a finding shows a real
  bug, tell the user before changing behaviour.
- **Suppressions** (D-3) name one rule and a reason. The review reads each of them.
- **Never loosen a check to pass a PR:** a limit, a rule set or the layer table
  changes only with the user's agreement, recorded as a decision. Assigning a new
  component to its layer needs no decision; an exception (D-12) does.
- **Splits (Q7) come after tests.** A function without tests for the paths that move
  gets them first, in a commit of their own.
- **No security weakness in the plan or a PR.** This repository is public. A finding
  of the workflow or CodeQL checks that shows one follows the
  [feedback rules](../../docs/agent-workflow.md#feedback).

## Facts to check

- Q2a: which of the shared warnings the Arm and Xtensa compilers report beyond the
  native build (design §3 measured the native and host builds only).
- Q2b: that `-Wstack-usage` works on Xtensa GCC as on Arm, and the frames of the
  S3, S3 aux, F411 and fixture builds.
- Q5a: that clang-tidy 22.1.8 on Linux reproduces the findings of
  [the plan](phase-q5a.md#the-profile), measured on Windows.
- Q6a: how a CodeQL result is suppressed in the source, and that its results can be
  read in the job, so that `CI passed` stays the only gate.

## Gate

- Phases that touch `.github/` or `tools/validation/` already select every job in
  `amd64`. No `ci:full`, except Q2a and Q2b, whose flags also compile on `arm64`.
- Q3: one nightly run with every suite clean.
- Each phase records the CI time its check adds.

## Bench

- The bench runs are in Q8 (D-18). A phase before it that changes device behaviour,
  stack use or the file layout of a target adds a check to
  [plans/hardware-checks](../hardware-checks/README.md) naming Q8, with what changed
  and the pass criteria. This takes the place of the bare-board run that the root
  `CLAUDE.md` asks of such a PR (D-27).
- A change to boot, update or safety code isn't postponed: its bench run is part of that
  phase's gate. Known today: Q2b (`runBoot`), Q4 (the diag sink and OTA, D-39) and Q7c
  (`boot`, and the H723 loader's update engine, D-59).
- Q8 asks before driving outputs, as [docs/bench.md](../../docs/bench.md) says.

## Related initiatives

- [Code duplication](../code_duplication/workflow.md): X5 changes the STM32 platform
  code that Q2b, Q4 and Q5a also touch, and shares the decoders in
  `protocol/src/aux_link/cyclic.cpp` whose frames Q2b shrinks. X8 reduces the fixture
  code that Q2a and Q2b change. Agree the order with the user when both are open. Both
  initiatives change `tools/dup/baseline.yaml`: whoever merges second runs
  `python tools/dup.py update`. Q1 removes the upload that X1a added; the gate stays.
- [CI gate](../ci_gate/workflow.md): its rules on drafts, `quick` and the single gate
  hold here. Q1 and Q4 add to `quick`, which must stay near one minute.
- [Aux controller](../aux_controller/workflow.md): Q4's table covers its firmware, so
  a new aux target joins the table in its own PR.
- [HIL automation](../hil_automation/workflow.md): its phase D adds to the fixture and
  then follows Q2a's warnings and Q2b's limit.
- [Hardware tests](../hw_tests/workflow.md): Q8 uses the runner as its T8 and T11 leave it.
- [Pin drive](../pin_drive/workflow.md): its bench phase P5 uses the same boards. Run
  it from a commit before Q2a, Q2b and Q4 merge, or record which of them it includes, so a
  failure can be traced.
