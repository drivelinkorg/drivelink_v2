# Simulation — Roadmap

[Design](design.md) · [Decisions](decisions.md) · [Status](status.md) ·
[Workflow](workflow.md).

The audit is finished ([report](audit.md)). Only the audit and the planning are laid out. SIM2 adds the implementation
phases. One PR for each phase, documents only, no `ci:full` and no bench.

## Order

| Wave | Phases |
|---|---|
| 1 | SIM1a, SIM1b, SIM1c, at the same time if wanted |
| 2 | SIM1d |
| 3 | SIM2 |
| Later | Implementation, after the user has approved the plan |

Three SIM1 sessions at once use up the usual limit of three, so `hw_tests` work waits meanwhile.

The user's request calls these Phase 1 (SIM0), Phase 2 (SIM1a to SIM1d) and Phase 3 (SIM2).

## SIM1 — Audit

### SIM1a — Hardware tests, history and baselines

- **Scope:**
  - Bring the `hw_tests` inventory up to date with `main`, T1 to T6 as far as merged, by listing
    the differences only.
  - Give every hardware case and every open check a class, a confidence and a reason
    ([design §6](design.md#6-audit-method)). Start with the bare-board suites of both mains and
    the wired aux pairs (D-11).
  - An area table: the paths of each area, the cases that a change there selects today
    (`tools/hil.py`, hw_tests/D-35) and their classes. It shows which cases keep an area on the bench.
  - Defects that hardware found: from the hardware log, PR descriptions, issues and fixes. For
    each, whether software could have caught it, and with what.
  - The reverse: bench runs for PRs that found nothing, by changed area.
  - The baseline of every measure in [design §4](design.md#4-measures), with its counting rule.
  - The list of paths and cases that count as boot, update and safety.
- **Depends on:** SIM0.
- **Gate:**
  - No case or open check without a class, and no Keep without a listed reason and its evidence.
  - Every firmware path that selects a hardware case belongs to an area.
  - Every measure has a baseline that can be counted again from its rule, or the reason why it can't
    be measured.
  - The defect history names its sources and window, and says for each defect whether software could
    have caught it.
  - The list of boot, update and safety paths and cases is complete enough for the user to confirm.
- **Plan:** [phase-sim1a.md](phase-sim1a.md)

### SIM1b — Simulation architecture and parity

- **Scope:**
  - A map of vdev, the native backends, `i2c_sim`, `mod_mock`, the simulated aux and its plant, the
    native fakes, and the tests that use each.
  - Parity: for each core service, module type, bus, aux function and platform backend, whether
    the simulation runs production code, a model, a fake or nothing, and what that hides.
  - Fidelity and reproducibility: clocks and scheduling, seeds, tests that depend on PC load (issue
    #439, the 10 Hz test rates).
  - Quality: redundancy between fakes, models and backends; seams; what a new main, aux and module
    costs, walked through on paper for one part of each family of D-12.
  - Use by agents and on the PC: starting, scenarios, state and results, debugging, VS Code.
  - Test time on Linux and Windows, by group, against the CI budget (D-10).
  - Technical debt and gaps, each with its effect on the bench.
- **Depends on:** SIM0.
- **Gate:** a parity row for every module type in the [platform reference](../../docs/platforms.md),
  every core service and bus, every component directory below `firmware/platforms/esp_idf/` and
  `firmware/platforms/stm32/`, every aux function, and `aux_controller/runtime/`. Each finding points at
  code or a measurement.
- **Notes:** measurements use vdev and the native tests on the PC or CI results, never a board.
- **Plan:** [phase-sim1b.md](phase-sim1b.md)

### SIM1c — External tools and trials

- **Scope:**
  - Candidates by purpose: MCU and board emulators, SDK host builds, peripheral and bus models,
    plant and sensor models, deterministic scheduling and fault injection. QEMU, Espressif's QEMU
    and Renode are assessed in any case. The search is open to others.
  - For each: licence, activity, supported parts and peripherals for the S3, H723 and F411 and for the
    families of D-12, use in CI, speed, effort to add a missing peripheral.
  - Trials (D-7, D-8) for the candidates that could change a decision, with real DriveLink images.
  - How comparable firmware projects reduce hardware testing, where a primary source describes it.
- **Depends on:** SIM0.
- **Gate:** each candidate, with QEMU, Espressif's QEMU and Renode among them, has a verdict (adopt,
  consider, reject) with its reason, and a rating for each family of D-12. Each trial has its
  question, commands and outcome. Nothing breaks D-9.
- **Notes:** if the trials don't fit in one session, the documents merge first and the trials
  become a phase of their own, on which SIM1d then depends too.
- **Plan:** [phase-sim1c.md](phase-sim1c.md)

### SIM1d — Audit report

- **Scope:**
  - `audit.md` joins the three parts: verified findings, assumptions, limits and opportunities.
  - Options with benefit for the main measure, effort, complexity, upkeep and risk. A ranking,
    without a detailed plan.
  - The share of firmware PRs that could go without a bench run, as a range with its assumptions.
  - A proposal for each planned phase of `hw_tests` and for `hil_automation` D: keep, shrink or drop
    (D-2). With the user's yes, their roadmaps and decision logs change in this PR.
  - The findings gone through with the user, and the answers as decisions.
- **Depends on:** SIM1a, SIM1b, SIM1c.
- **Gate:** every number in the report is traceable to an evidence document. Contradictions
  between the parts are resolved or named. The user has answered the questions that SIM2 needs.
- **Plan:** [phase-sim1d.md](phase-sim1d.md)
- **Notes from earlier phases:**
  - SIM1a: 33 of the 53 firmware PRs of its window touch the boot, update and safety list, so the list
    limits the main measure. [Section 3](audit-hardware-tests.md#3-boot-update-and-safety) asks the user to
    confirm it, and whether equal object code may stand for the bench run and whether `diag` belongs on it.
  - SIM1a: tests alone take no area off the bench, because a suite is selected whole. The selection
    by case (hw_tests T10a) has to come with them.
  - SIM1a: five classes and four past defects depend on whether SIM1c can run a real image.
  - SIM1c: it can, for the S3, the H723, the F411 and the wired pair. [Its table](audit-external-tools.md#what-this-means-for-sim1as-open-classes)
    goes through the classes and defects of SIM1a.
  - SIM1c: a pass in an emulator proves a driver only as far as the model checks it; five of eight planted
    faults went unnoticed. Renode's verdict hangs on who keeps the models.

## SIM2 — Implementation plan

- **Scope:**
  - Architecture and approach in `design.md`, with the alternatives and why they lost.
  - Implementation phases in `roadmap.md` and `status.md`, ordered by their effect on the main
    measure against effort and risk, each with acceptance criteria that software alone can check.
  - Expected effect on every measure, risks with their answers, migration, and how success is
    measured afterwards.
  - The areas whose bench rule should change, with the evidence each needs (D-3, D-5), and the full
    bench run on `main` ([design §8](design.md#8-left-open-for-sim2)).
  - What stays dependent on hardware, and why.
- **Depends on:** SIM1d.
- **Notes from earlier phases:**
  - SIM1d: portable code comes first (D-33). The ranked options are in [audit §5](audit.md#5-options), and what
    is left to settle in [design §8](design.md#8-left-open-for-sim2).
  - SIM1d: these came here from other initiatives and need a phase: malformed and cut replies in `bus.sim`
    (D-30), an aux layout in the agent and ROS tests (D-32), motor and sensor models (D-31). The aux layout has
    to come before the end of hw_tests T12, which removes the old script.
  - SIM1d: `host/test/hil/_conformance.py` names the dropped phase D2 as the reason why it skips the full IMU
    checks. The phase that brings the sensor models gives it a new one.
  - SIM1d: until the malformed replies run in the simulation, `aux-fixture-timing` and `f411-aux-timing` keep those
    parts open.
- **Gate:** the user has approved the plan. No implementation phase starts before that.
- **Plan:** [phase-sim2.md](phase-sim2.md)
