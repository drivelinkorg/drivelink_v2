# Hardware testing audit

An evidence-based audit of all hardware-related testing in DriveLink. It is the
evidence behind this folder's initiative and **contains no plan, no phases and no
decisions** itself: those are in [design.md](design.md), [roadmap.md](roadmap.md) and
[decisions.md](decisions.md).
Nothing in tests, tools, CI or docs was changed for it, apart from this folder and
its line in the [docs index](../../docs/README.md).

- **Revision:** `d5d388d030810bfd36d83bd637b05d115836dd6b` (`main`, 2026-12-27).
  Line numbers refer to it.
- **Private repository:** `drivelinkorg/drivelink-hil-ops`, `main` on the same day.
- **Frozen:** the audit documents aren't updated. The initiative's
  [status](status.md) shows what has been done about the findings.

## Scope

ESP32-S3 and STM32H723 mains; ESP32-S3 and STM32F411 auxes on SPI and I2C; the
RP2350 fixture; HIL runner, bench scripts, firmware-side test programs, GUI, agent
and ROS checks that need a device, deferred and manual procedures, scheduled and
manual workflows, VS Code integration, and use of ST-Link. Software-only tests
appear only where they decide what a hardware test adds.

## Documents

| Document | Read it for |
|---|---|
| [current-architecture.md](current-architecture.md) | Boards, layers, suites, locks, approvals |
| [test-inventory.md](test-inventory.md) | Every test, with ID, needs, status and time |
| [main-controller-parity.md](main-controller-parity.md) | S3 against H723; a third main |
| [aux-controller-parity.md](aux-controller-parity.md) | S3 against F411, SPI against I2C, combinations |
| [redundancy-audit.md](redundancy-audit.md) | Overlaps, each with one class |
| [performance-audit.md](performance-audit.md) | Measured time, failures, selection, missing measurements |
| [automation-audit.md](automation-audit.md) | What needs a person, why, and approvals |
| [stlink-assessment.md](stlink-assessment.md) | Uses, limits and risks of the probes; decisions to revisit |
| [execution-workflow-audit.md](execution-workflow-audit.md) | Nightly, dispatch, release gate, VS Code, evidence |
| [findings.md](findings.md) | 29 findings with causes, options and risks |
| [open-questions.md](open-questions.md) | Decisions for the user, and measurements |

For planning, start with this page, `findings.md` and `open-questions.md`, which
also holds the user's answers of 2026-12-27.

## Executive summary

1. **Architecture.** The bare-board core is sound: one runner with locks, state
   checks, automatic restore, reruns and reports. Around it stand separate bench
   scripts with their own rules, reports and prompts.
2. **Main controllers.** One pytest case runs on both. Core and safety cases run
   on the S3 only; update and recovery cases mostly on the H723 only. The largest
   gap is stall, crash and watchdog behavior on the H723. On the S3 it is the real
   OTA update.
3. **Aux controllers.** Common cases are shared between S3 and F411, which works
   well. All wired cases need an operator, none is in a suite, and S3 main × F411
   can't be tested. These tests found the most hardware-only defects.
4. **Redundancy.** Little is plainly redundant: one duplicate case and one
   duplicate entry point. The larger overlaps are choices of depth: the generic
   image, long clock runs, two fixture modules.
5. **Time.** Flashing is 2 % of the runner's time; test bodies are 64 %, and fixed
   waits are 40 % of the S3's and 81 % of the H723's bare tests. The biggest delay
   is outside the runs: PRs waited 2 to 40 hours for a bench part of 10 to 60
   minutes.
6. **Unattended runs.** Bare and recovery suites already are. Wired suites can run
   hands-free after the user confirms the wiring; the F411's buttons are the main
   obstacle, and ST-Link can remove it.
7. **ST-Link.** Already used by hand with good results, but no tool, rule or
   inventory entry supports it. It could remove the F411's manual flashing and
   resets and improve diagnosis. It must not replace OTA, ROM DFU, real pin reset
   or power-loss tests. The probe seen here is a clone with a placeholder serial,
   so two probes may be indistinguishable.
8. **Nightlies.** 3 of 19 passed, on a bench that was never set up for them; none
   found a firmware defect. Ending them loses little. The release check reads a
   `nightly` suite run and isn't enforced, which is accepted for now.
9. **VS Code.** No task starts any HIL, H723, F411, aux or fixture test.
10. **One defect for early attention:** `aux_hil_bench.py --main h723` locks the
    wrong board (HWT-07).

## Method

- Read the implementation of the runner, harness, library, bench scripts, flash
  tools, selection rules, VS Code files, workflows and the private repository.
  Documents were checked against code.
- Parsed the retained evidence in `C:/hil/state`: 149 runner reports, their CLI
  transcripts, 119 aux reports and session folders.
- Queried GitHub Actions, PRs and issues, and 25 local agent sessions.
- Ran the changed-path selection offline on sample paths.
- **No hardware was touched**, and no test, build or flash was run.

### Evidence labels

| Label | Meaning |
|---|---|
| verified | Read in code or computed from retained evidence |
| documentation-only | Stated in a document, not checked |
| inferred | A conclusion from verified facts |
| hypothesis | Plausible, untested |
| estimate | A number derived, not measured |

## Limitations

- **One PC.** Runs made elsewhere, or with another state folder, are missing.
- **Aux times are unknown:** the reports hold no timestamps.
- **Human waiting** can't be split into approval, wiring and absence.
- **Selection effect:** hardware runs mostly tested changes that had passed CI, so
  "never failed" says little about a case's value.
- **Nightly results** come from a bench that was never prepared for them. The logs
  of two nights (2026-12-11, 2026-12-19) name no cause.
- **ST-Link:** the second probe was not seen; no speed was measured. Statements on
  tool behavior come from ST and OpenOCD sources.
- **Not read:** the human guide, by repository rule. ROS and Pi procedures were
  read, not judged by results, since few runs exist.
