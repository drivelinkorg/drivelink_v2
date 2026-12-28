---
name: Simulation
prefix: SIM
branch_prefix: simulation
base: main
roadmap: roadmap.md
state: active
---

# Simulation — Workflow

Phases run with `/phase simulation [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds.

## Read

- [design.md](design.md), all of it, in every phase. SIM2 also reads the [audit report](audit.md).
- [vdev](../../host/vdev/README.md) and [i2c_sim](../../firmware/components/i2c_sim/README.md).
- SIM1a and SIM1d: the `hw_tests` [inventory](../hw_tests/test-inventory.md),
  [performance audit](../hw_tests/performance-audit.md),
  [redundancy audit](../hw_tests/redundancy-audit.md), [design](../hw_tests/design.md) and
  [roadmap](../hw_tests/roadmap.md). They describe `d5d388d0`: check a fact before relying on it.

## Extra rules

- **No implementation before the plan is approved.** SIM1a to SIM2 merge documents only. Code
  written for a trial or a measurement is never merged (D-7).
- **No hardware.** No phase runs, flashes or connects to a board, except the one that SIM2 names for
  the checks deferred under D-4. Evidence of earlier runs may be read.
- **No firmware edit under D-4 merges** before SIM2 has named that phase.
- **Boot, update and safety code** isn't edited here (D-4). A PR that changes it keeps its bench
  run (D-3, D-15), except as D-24 and D-25 will allow once a phase writes them into the rule.
- **No weaker check.** A limit or an assertion never gets looser to make a software test count. A
  bench rule changes only with the [evidence bar](design.md#5-evidence-bar) met and the user's yes.
- **The user decides** each change to the bench rule of a PR (D-3) and each change to the
  `hw_tests` or `hil_automation` roadmap (D-2). The audit only proposes them.
- **Trials** (D-7 to D-9): in containers or WSL, with free and open source tools from the
  project's official release page. Record the version and the checksum. No firmware image, source or log goes to an
  outside service.

## Facts to check

- What an emulator supports comes from its own documentation or source at a named version, or from
  a trial. A claim from memory or a third-party article is marked as an assumption.
- Behavior of silicon that decides a "keep" comes from the datasheet, reference manual or errata,
  or from a recorded defect.

## Gate

No `ci:full` for SIM0 to SIM2. SIM2 sets the gates of the later phases, within the CI
budget of D-10.

## Bench

None for SIM0 to SIM2. SIM2 names the phase that runs the checks deferred under D-4, as part of the
full bench run on `main`.

## Related initiatives

- [Hardware tests](../hw_tests/workflow.md): the audit went through its planned phases (D-29, D-30, D-32). Its
  T10a owns the table of code areas that selects cases by changed paths (hw_tests/D-35), and a changed
  bench rule goes into it. Injected replies (from T17) and the agent and ROS cases (from T12) came here.
- [HIL automation](../hil_automation/workflow.md) phase D keeps only the UART endpoint (D-31). Motor and sensor
  models grow here.
- [Static analysis](../static_analysis/workflow.md) moves code in vdev and the firmware (Q7, Q8):
  expect conflicts once implementation starts.
- [Code duplication](../code_duplication/workflow.md): its baseline covers the native fakes and
  vdev's backends. code_duplication/D-58 keeps the four I2C masters independent on purpose.
