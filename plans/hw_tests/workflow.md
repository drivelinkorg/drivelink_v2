---
name: Hardware tests
prefix: T
branch_prefix: hw_tests
base: main
roadmap: roadmap.md
state: active
---

# Hardware tests — Workflow

Phases run with `/phase hw_tests [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds.

## Read

- [design.md](design.md): the sections the phase names, and §13 (coverage ledger).
- The [findings](findings.md) that the roadmap gives to the phase. Open the other audit
  documents only for the topic at hand. They describe `d5d388d0`: check a fact before
  relying on it.
- [docs/bench.md](../../docs/bench.md): the sections for the boards of the phase.
- Phases that plan or change the fixture (T9a, T11, T15 to T17): the
  [fixture rules](../../fixture/CLAUDE.md) and its
  [protocol](../../fixture/docs/protocol.md).

## Extra rules

- **No coverage is lost silently.** From T4 on, the ledger decides. Before that, the PR
  lists every case that it changes, moves or removes.
- **Old and new once on the same firmware** before an old case, script or module goes. Both
  results stand in the PR.
- **Never loosen a limit to make a case pass.** A changed limit needs a measured reason in
  the code and in the PR.
- **Real paths stay real** (D-10): no ST-Link in place of OTA, ROM DFU, a pin reset or a
  power cut. No verdict from a halted core on watchdog, stall or timing.
- **Option bytes are never written** (D-13).
- **Ask before** changing the fixture protocol or a safety rule, and before a wired run
  without a valid confirmation (D-2, D-11, D-14). Until T9a stores confirmations, ask for each
  wired run.
- **A person at the bench** (D-49): an agent never answers an attended or powered question, and
  never starts such a case without the user at the terminal or the panel.
- **No SWD connection** while a motor or supply is declared, without the user's yes (D-51).
- **No aliases or shims:** old names, options and scripts go in the PR that replaces them.
- The guard around the bench (locks, preflight, restore, recovery record) changes only with
  offline tests for the interrupted cases.

## Facts to check

- T3: what each tool does to the watchdog during a halt, and which debug bits stay set
  afterwards (RM0468, RM0383).
- T7: that an extension host loads `.ts` files, in the VS Code version on the PC.
- T9a, T11, T15: levels on NRST, SDA and SCL with the 330 Ω resistor and the pull-ups fitted.
- T17: that the present edge capture keeps up with the edges of SCL at 400 kHz, or of CS.

## Gate

- `hil-unit` covers the runner, the harness and the scripts. A phase that adds a check
  (T7) gets `ci:full`.
- A PR that adds cases to a group records the group's time before and after.

## Bench

- The roadmap names the boards and the user's part for each phase. Bench runs aren't
  deferred, except where equipment is missing; the check then goes to
  [plans/hardware-checks](../hardware-checks/README.md).
- Group the wiring as in the roadmap's "Bench visits". After a visit, update the notes in the
  inventory.
- At most three sessions at once, and one at a time on a board.

## Related initiatives

- `static_analysis` Q8 runs after T8 and T11 (D-16, D-50); T12 waits for it, and Q8 waits for
  Q7b to Q7e. Q7c changes firmware
  that these cases run: rebase before a before-and-after comparison.
- `hil_automation` keeps the UART endpoint of phase D. It uses the runner as this initiative leaves it, and
  shares the fixture's free pins with T11, T15 and T17. T9a makes the pin plan for all of them.
- `aux_controller` phase 12 and `hil_automation` phase E moved here (D-15).
- [Simulation](../simulation/workflow.md) moves cases to software. Its
  [audit](../simulation/audit.md#7-planned-phases-of-the-neighbors) went through the phases planned here
  (D-75 to D-77). A case leaves the bench part of a PR only through the table of T10a, with the evidence
  that simulation/D-5 asks for.
- `code_duplication`: moving cases touches files in its baseline; run `python tools/dup.py
  update` for a changed copy.
