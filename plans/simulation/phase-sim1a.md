# SIM1a — Hardware tests, history and baselines

[Roadmap](roadmap.md#sim1a--hardware-tests-history-and-baselines) · Design
[§4](design.md#4-measures) to [§7](design.md#7-deliverables) · Decisions D-1 to D-5, D-11, D-13 to
D-19.

The phase writes `audit-hardware-tests.md`, the evidence document. Everything refers to `main` at
`b1fb0781` (2026-12-28). The scripts that count something stand in its appendix; they aren't
merged as tools.

## Steps

1. **Inventory update.** What changed since `d5d388d0`, as a list of differences. Work in open PRs
   is named as coming and gets no class.
2. **Boot, update and safety.** The list of paths and cases, by file (D-18, D-19).
3. **Classes.** Each hardware case and each open check: class, confidence, reason, evidence, and
   what the simulation lacks. Bare-board suites and wired aux pairs first (D-11).
4. **Area table.** Paths, the cases that `tools/hil.py` selects today, their classes, and which
   cases keep the area on the bench.
5. **History.** Defects that hardware found since 2026-11, each with whether software could have
   caught it and with what. Bench runs that found nothing, by area.
6. **Baselines.** Each measure of design §4 with its counting rule. The main measure covers the PRs
   merged from 2026-12-14 to 2026-12-28 (D-16, D-17).
7. **Completeness.** Scripts check the gate below.

## Gate

No `ci:full`, no bench. The gate of the roadmap section:

- No case or open check without a class, and no Keep without a listed reason and its evidence.
- Every firmware path that selects a hardware case belongs to an area.
- Every measure has a baseline with its rule, or the reason why it can't be measured.
- The history names its sources and window, and says for each defect whether software could have
  caught it.

## Exit criteria

The gate holds, and the list of boot, update and safety paths and cases is ready for the user to
confirm in SIM1d.
