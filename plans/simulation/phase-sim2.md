# SIM2 — Implementation plan

[Roadmap](roadmap.md#sim2--implementation-plan) · Design [§8](design.md) · Decisions D-34 to D-42 ·
[Audit report](audit.md). Documents only.

## Steps

1. **Decisions.** The user's answers of the planning as D-34 to D-42.
2. **Design.** `design.md` gains the architecture with the alternatives and why they lost, the new bench rule,
   the full bench run on `main`, targets and limits, risks, migration, and what stays on hardware.
   Its open points for SIM2 go.
3. **Estimate of the bench length.** The minutes that today's and the planned selection give the 53 PRs of
   the baseline, from the runner's times of each case. The script stays in the scratch folder; its rule and output
   stand in the design.
4. **Phases.** SIM3 to SIM15 in `roadmap.md` and `status.md`, each with scope, dependencies, gate and acceptance
   criteria. `workflow.md` gets the rules, gates and bench of the implementation.
5. **Neighbors.** The `hw_tests` roadmap: T10a's part in the new rule, and the phase that T12 waits for.
   The open checks whose injected replies have a phase again.

## Gate

`validate.py quick` and the affected CI jobs; no `ci:full`.

## Bench

None. No board is touched.

## Exit criteria

- Every open point of design §8 has an answer or a named phase that settles it.
- Every implementation phase has acceptance criteria that software alone can check, SIM10's bench part aside.
- Each note that the audit left for SIM2 is in the scope of a phase.
- Every number names its source or its rule.
- The user has agreed to the plan. No implementation phase starts in this PR.
