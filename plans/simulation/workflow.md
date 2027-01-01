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

- [design.md](design.md): §1 to §5, §9 to §13 and what the phase's roadmap section names. The [audit report](audit.md) and its evidence
  only where the roadmap points at them.
- [vdev](../../host/vdev/README.md) and [i2c_sim](../../firmware/components/i2c_sim/README.md).
- SIM1a and SIM1d: the `hw_tests` [inventory](../hw_tests/test-inventory.md),
  [performance audit](../hw_tests/performance-audit.md),
  [redundancy audit](../hw_tests/redundancy-audit.md), [design](../hw_tests/design.md) and
  [roadmap](../hw_tests/roadmap.md). They describe `d5d388d0`: check a fact before relying on it.

## Extra rules

- **SIM0 to SIM2 merge documents only.** An implementation phase starts when the user starts it. Code
  written for a trial or a measurement is never merged (D-7).
- **No hardware,** except in Part 2 of SIM10, on the bare boards in Part 2 of SIM7 (D-68) and in the full bench runs that the user starts
  ([design §12](design.md#12-full-bench-run-on-main)). Evidence of earlier runs may be read.
- **No firmware edit is planned.** A phase that finds it needs one asks first. Under D-4 its check is deferred to the
  next full bench run, SIM10's or a later one.
- **Boot, update and safety code** isn't edited here (D-4). A PR that changes it keeps its bench
  run (D-3, D-15), except as D-24 and D-25 will allow once a phase writes them into the rule.
- **vdev holds no second version of device code** ([design §9](design.md#9-architecture)). A new stand-in is a backend, a model behind a
  seam, or a fault injector.
- **Free areas.** Only the user frees an area, and never while a full bench run is overdue (D-40).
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

- No `ci:full`, except once in SIM6 and SIM8 for their new CI jobs.
- Each phase that adds tests names in its PR what they add to the CI time, against the limits of
  [design §13](design.md#13-targets-and-limits) (D-10). Longer runs go to a nightly job without hardware.

## Bench

Only SIM10, as Part 2: the first full bench run on `main`. Wired runs need the user's yes each time.
SIM7's Part 2 runs its changed cases on the bare S3 and the bare H723, unwired (D-68).
SIM6's Part 2 is a trial of its tool on the Windows PC, without a board (D-53).
SIM8 and SIM4b (D-77) have a Part 2 on the user's PC without a board, and SIM14 has one if the user keeps its models.

## Related initiatives

- [Hardware tests](../hw_tests/workflow.md): the audit went through its planned phases (D-29, D-30, D-32). Its
  T10a owns the table of code areas that selects cases by changed paths (hw_tests/D-35). SIM10 waits for it and adds
  the field that frees an area. Injected replies (from T17) went to SIM12b, the agent and ROS cases (from T12) to SIM12a.
- [HIL automation](../hil_automation/workflow.md) phase D keeps only the UART endpoint (D-31). Motor and sensor
  models grow here (SIM7).
- [Static analysis](../static_analysis/workflow.md) moves code in vdev and the firmware (Q7, Q8):
  expect conflicts once implementation starts.
- [Code duplication](../code_duplication/workflow.md): its baseline covers the native fakes and
  vdev's backends. code_duplication/D-58 keeps the four I2C masters independent on purpose.
