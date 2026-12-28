# SIM1d — Audit report

[Roadmap](roadmap.md#sim1d--audit-report) · Design [§4](design.md#4-measures) to
[§8](design.md#8-left-open-for-sim1d-and-sim2) · Decisions D-14, D-24 to D-33. The evidence is that of
SIM1a to SIM1c, pinned to `main` at `b1fb0781`.

## Steps

1. **Decisions.** The user's answers of the planning as D-24 to D-33.
2. **Report** `audit.md`, a few pages:
   - verified findings, assumptions, limits and opportunities, each with its evidence document;
   - contradictions between the three parts, resolved or named;
   - classes that SIM1c's trials change;
   - options with benefit for the main measure, effort, complexity, upkeep and risk, in a ranking;
   - the share of firmware PRs that could go without a bench run, as a range with its assumptions and
     the script that counts it;
   - a verdict for each planned phase of `hw_tests` and for `hil_automation` D.
3. **Design and notes.** `design.md` takes up the safety list, equal code, the split of areas and the
   new measure. SIM2 gets its notes in `roadmap.md`.
4. **Neighbors** (D-29 to D-32): roadmap, status, design, workflow and decision log of `hw_tests`; the
   same for `hil_automation` D; the `phase:` and text of the open checks that this moves.
5. **Number check.** A script in the scratch folder, not merged, looks up every number of the report in
   the evidence documents or in the output of its script.

## Gate

`validate.py quick` and the affected CI jobs; no `ci:full`.

## Bench

None. No board is touched.

## Exit criteria

- Every number in the report is traceable to an evidence document or to the script in the report.
- Contradictions between the parts are resolved or named.
- Every planned phase of `hw_tests` and `hil_automation` D has a verdict that the user has agreed to.
- What SIM2 still has to settle is listed in `design.md` §8.
