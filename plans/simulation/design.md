# Simulation — Design

What this initiative is for, how the audit works and what it delivers. It proposes no
architecture: SIM2 adds that, from the audit's findings. Decisions are cited as `D-n`
([decisions.md](decisions.md)).

## 1. Goal

Hardware testing is the biggest bottleneck in DriveLink's development. The goal is to
**let as many firmware PRs as possible merge without a bench run** (D-1), without losing quality,
reliability or safety.

Further goals:

1. More capable, reliable and maintainable simulation.
2. As much meaningful parity between virtual and physical devices as pays off.
3. A structure that takes new mains, auxes and modules without copies (D-12).
4. Better use by CI, AI agents and the user on the PC (D-6).
5. Little duplication between production code, simulation and tests.

## 2. Scope

**In scope:** vdev, `i2c_sim`, `mod_mock`, the simulated aux controllers and their plant, the
native backends, the native fakes of firmware and aux, the vdev and native tests, the tools that
start them, and external emulators and simulators. ESP32-S3 and STM32H723 mains, ESP32-S3 and STM32F411
auxes.

**Out of scope:**

- Hardware runs of any kind, and changes that need hardware qualification beyond D-4.
- Edits to boot, update and safety code (D-4), and changes to their bench rule (D-3).
- The runner, the fixture and ST-Link: `hw_tests` and `hil_automation` own them (D-2).
- A simulator for end users (D-6), paid or cloud tools (D-9).
- Changes to the wire or a safety rule. If the audit finds a reason for one, it asks.

## 3. Where we start

Facts known when the initiative was planned. The audit checks and extends them.

| Fact | Source |
|---|---|
| vdev runs the real core, controller, servo, I2C, IMU and aux link modules on native backends, under both main-board profiles | [vdev](../../host/vdev/README.md) |
| vdev doesn't register `actuator.pwm_dir`, `feedback.quadrature` or `bus.spi`, and can't show image execution, flash timing, power loss or a watchdog reset | [vdev limits](../../host/vdev/README.md#limits) |
| 149 runner reports from 2026-12-08 to 2026-12-27: 24.2 h, 23 % of it in runs that gave no pass. Main boards on one PC only: the 119 reports of wired aux runs hold no times | [performance audit](../hw_tests/performance-audit.md) |
| Ten sampled PRs waited 2 to 40 h between the end of the software part and the bench result | [performance audit](../hw_tests/performance-audit.md#waiting-for-people) |
| 10 case bodies run both on vdev and on the bench | [redundancy audit](../hw_tests/redundancy-audit.md), R-07 |
| Median CI run of a PR about 10 min, over 66 successful runs (maximum 37) | [performance audit](../hw_tests/performance-audit.md#local-against-ci) |
| The agent docs, plans and decision logs name no evaluation of an MCU emulator | Search for QEMU, Renode and Wokwi, 2026-12-28 |

## 4. Measures

SIM1a sets the exact counting rules and the baseline, so that the same count can be repeated later.

| Measure | Role | Meaning |
|---|---|---|
| PRs without a bench run | **Main** (D-1) | Merged PRs that change device firmware and needed no bench run, as a share of all merged PRs that change device firmware. A PR with a deferred or skipped bench check doesn't count as one that needed none; these PRs are shown in a column of their own |
| Wait for the bench | Secondary | Time from the last software change or green CI to the recorded bench result |
| Bench time | Secondary | Hours of runs each week, by board and suite, with runs that gave no pass. Wired aux runs: a marked estimate, or "not measurable" |
| Time at the bench | Secondary | Visits of the user: wiring, buttons, attended cases. Estimated where nothing is recorded |
| Open deferred checks | **Guard** | Number in `plans/hardware-checks`, by what they need. Those that this initiative adds are counted apart |
| Escaped defects | **Guard** | Defects in an area that no longer needs a bench run for each PR, whoever finds them: a bench run, a later test or use. Shown with the date and commit of the last full bench run, since no run means no findings. Each is examined |
| CI time | **Guard** | Of PRs that change device firmware: the median, within D-10, and the 90th percentile |

SIM2 sets a limit for each guard. A better main measure doesn't count as success if a guard exceeds
its limit.

## 5. Evidence bar

A hardware case is replaced or reduced, in frequency or in scope, only with both proofs (D-5):

1. **Fault proof.** For each behavior that the case checks and software takes over, a fault is
   injected and the software test fails. The fault goes into the production code that both tests
   run, not into a fake or a model.
2. **History.** The software test would have caught each past defect that the hardware case found in
   that behavior. A defect that it would have missed means that the behavior stays on hardware. Where
   no defect is recorded, the reason why none applies is written down.

"Never failed" is weak evidence: most hardware runs tested changes that had already passed CI
([limits of the `hw_tests` audit](../hw_tests/README.md#limitations)).

**An area** loses its bench run for each PR only when every case selected for it is replaced or
reduced out of the PR part, the user has agreed (D-3), and the full bench run on `main` is defined and
has passed once.

The audit judges whether a case **could** meet the bar. The proofs themselves are part of the
implementation.

## 6. Audit method

### Classes

Every hardware case and every open hardware check gets one class:

| Class | Meaning |
|---|---|
| Replace | A software test could give the same verdict. The hardware case could go |
| Reduce | Software could cover the behavior. The hardware case runs less often, or a smaller part of it stays |
| Keep | It needs hardware |

- Each row has a confidence (high, medium, low) and says what the simulation lacks today.
- **Keep** needs one of these reasons, with evidence: silicon or peripheral behavior, real timing,
  electrical or wiring, flash and power loss, generated code or SDK, physical plant or sensor, a
  person's judgment.
- **Boot, update and safety** (D-3, D-15). A PR that changes such code keeps its bench run. The cases
  are never classed Replace. Where software can give the same verdict, the class is Reduce: the case
  leaves the PR part of the other areas once it meets the evidence bar, and stays in the PRs that change
  such code and in the full bench run. SIM1a lists which paths and cases count as boot, update and
  safety, and SIM1d confirms the list with the user.

### Labels

Statements carry the labels of the [`hw_tests` audit](../hw_tests/README.md#evidence-labels):
verified, documentation-only, inferred, hypothesis, estimate. The report keeps verified findings,
assumptions, limits and opportunities apart.

### Trials

- A trial answers one question written down first, such as "does the unmodified S3 image reach its
  first status frame?".
- It ends when the question is answered or after about two hours of work. "Not answered in the
  time" is a result.
- It records tool version, checksum, commands, image commit, outcome and run time.
- A tool's documentation is read first. Trials go to the tools that could change a decision.

### Reproducible numbers

A number names its source, its window and the command or rule behind it. Small scripts that count
something appear in the evidence document. They aren't merged as tools.

## 7. Deliverables

| Phase | File | Content |
|---|---|---|
| SIM1a | `audit-hardware-tests.md` | Classes, history of defects and runs, baselines |
| SIM1b | `audit-simulation.md`, `audit-simulation-parity.md` | Architecture map, quality, gaps; the parity matrix |
| SIM1c | `audit-external-tools.md` | Candidates, trials, fit for each controller family |
| SIM1d | `audit.md` | The report: a few pages with findings, numbers, options and recommendations (D-14) |
| SIM2 | `design.md`, `roadmap.md`, `status.md` | Architecture, phases, acceptance criteria |

The audit files are frozen once SIM1d merges.

## 8. Left open for SIM1d and SIM2

| Topic | Settled in |
|---|---|
| Which areas may lose the bench run for each PR | SIM1d candidates, SIM2 decision |
| The full bench run on `main` (D-3): content, how the user sees that one is due, what happens after it finds a defect | SIM2 |
| The phase that closes the checks deferred under D-4, before any firmware edit | SIM2 |
| What happens to the planned phases of `hw_tests` and `hil_automation` D | SIM1d |
| Extending the present simulation, emulating real images, or both | SIM2 |
