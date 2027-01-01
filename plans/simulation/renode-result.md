# Renode for the H723's loader: the result

SIM14, step 10 of the [plan](phase-sim14.md). The unmodified loader and app of the H723 ran in Renode 1.17.1, driven by the real CLI over the UART
link. This page holds what came out. **The user keeps the models** (D-107).

## In short

| Question (roadmap) | Result | Needed for go |
|---|---|---|
| Planted faults found | 7 of 8 | 6 of 8 |
| False alarms in 14 clean runs | 0 | 0 |
| Lines of own models | 1,197, limit 1,200 | – |
| Effort | One cloud session of about 3.5 hours, with a review by a second agent (38 minutes) and the waits for CI | – |
| Time of the check | 264 to 402 s on GitHub's machines, the whole workflow about 9 minutes | – |

**Recommendation: go.** Both numbers that decide are met. The scenarios run code that no other software test runs, and they found faults in the flash driver, the
OCTOSPI driver, the NOR driver, the loader's watchdog and reset causes, and the copy of the old app. What speaks against it is the upkeep, [below](#what-it-costs-to-keep).

## The own models

Without blank lines and comments, as `tools/renode_h723.py` counts them:

| File | Lines | Models |
|---|---|---|
| `Bench.cs` | 71 | Trace, broken rules, resets and cuts |
| `Rcc.cs` | 252 | Clocks, clock gates, reset causes, supply |
| `Flash.cs` | 205 | The flash controller |
| `Octospi.cs` | 214 | OCTOSPI1 and its port |
| `Nor.cs` | 173 | The Puya PY25Q64HA |
| `Usart.cs` | 181 | USART3 with FIFO and timeout |
| `h723.repl`, `h723.resc` | 73, 28 | The board and its start |
| **Sum** | **1,197** | |

Beside them stand the runner, the rules, the NOR seed, the check with its workflow, the tests and the guide. The branch adds about 4,100 lines with the plan's estimate at 3,300.

The flash is an own model, though the plan named Renode's as stock. Renode's controller can't be cut and has no busy time, and it looks at a write only while `PG` is set. The plan's table of
facts was wrong there. This was read in Renode's source before any scenario ran, not after a fault had passed unnoticed.

## The scenarios against the board

All eight pass. The holds, measured in emulated time (allowed: 10 %):

| Case | Board | Renode |
|---|---|---|
| One group of 7 blinks, of 8 blinks | 3.2 s, 3.5 s | 3.20 s, 3.50 s |
| `hang`: LED off until the first hold | 12.9 s | 12.87 s |
| `fault`: from the end of the DFU pattern to the hold | 4.1 s | 3.85 s |
| `hang`: the same | 12.7 s | 12.41 s |

Installs, rollbacks and their interruptions end as on the board: the same slot, the same state, and one `OtaLoaderResumed` after each cut. Their times aren't compared.

## The 14 clean runs

On `4be78239`, which adds only the proof's workflow to the reviewed code (`710b60bd`), each on a GitHub machine of its own
([run](https://github.com/drivelinkorg/drivelink_v2/actions/runs/53040567910)). **All 14 passed,** with 83 rules of the models and 8 scenarios in each.

Two false alarms came before, during development, both from the runner and not from a model: Renode's console mixed the output of two threads, which parted or moved an answer that
the runner waited for. The review found the first, a run on the session's machine the second. Both were fixed before the proof by giving Renode's log a file of its own.

## The eight faults

Planted by a step on the CI machine, in the same run, and never committed. Each image built. "Found by" is the first check that failed in that scenario.

| Id | What was planted | Found | Scenarios that failed | Found by |
|---|---|---|---|---|
| RF-1 | Erase of the wrong sector | **Not counted** | All but the holds | "No verdict": the loader erased itself, and the CPU ran off to an address without memory |
| RF-2 | Programming without `PG` | Yes | All but the holds | Flash model: RM0468 4.7.3 |
| RF-3 | One byte too many for each transfer | Yes | All but `hang-hold` | No app answers within 300 s: the loader holds on 7 blinks from the start. In `crash-hold`, the time to the hold |
| RF-4 | No dummy cycles | Yes | All | NOR model: PY25Q64HA 10.1. In the holds, their time |
| RF-5 | Watchdog never started | Yes | `hang-update`, `hang-hold` | The reset that never came; no blink code |
| RF-6 | Reset flags never cleared | Yes | `crash-hold`, `hang-hold` | No blink code after three starts |
| RF-7 | Backup written over the new image | Yes | All but the holds | The CLI: the image that runs isn't the one uploaded |
| RF-8 | One look at the NOR's status instead of a wait | Yes | `install-cut` | A runs after the cut, not B |

**About RF-1.** Six scenarios fail, so the fault doesn't pass unnoticed. But the runner says "no verdict", because an access without a model looks the same whether the firmware
ran off or a model is missing. The plan counts only a failed check, a broken rule or a state that isn't reached, so it isn't counted. The runner wasn't changed for it, as the plan asks.

## What could move from the bench

Boot, update and safety cases never become Replace ([design §6](design.md#6-audit-method)). The class in the [audit](audit-hardware-tests.md) stays as it is until the user decides.

| Case | Class today | Could change to | What stays on the bench |
|---|---|---|---|
| H7-R2, install interrupted | Reduce, once a proof exists | Reduce. The proof is here: RF-8 fails, and cuts at three kinds of operation pass | One interruption instead of three, with real flash and NOR times |
| H7-R3, rollback without CONFIRM | Reduce, once a proof exists | Reduce, with less certainty: `rollback` fails with RF-2, RF-4 and RF-7, but already at its installation | One rollback in the full bench run |
| H7-R4, rollback interrupted | Reduce, once a proof exists | Reduce, with the same doubt: `rollback-cut` fails with these faults too, before its first cut | One interruption instead of two |
| H7-R6, hold after three failed starts | Keep | Reduce. RF-5 and RF-6 fail only in the holds and `hang-update`, and the times match the board within 10 % | One hold of `hang`: the real watchdog's clock and reset cause |
| BX-09, five more startup images | Keep | Keep. Its images didn't run. The watchdog's reset and cause were seen with `hang`, but the crash record, `selftest`, `starve`, `late-start` and `tim5-stall` weren't | All of it |

## What it costs to keep

- **The models are ours.** A driver that uses another register bit or NOR command gets "no verdict" until the model has it. Three lines are left below the limit, so the first such change needs the limit
  raised or the models made smaller.
- **A new Renode version** can change the interfaces that the models are compiled against.
- **Renode doesn't show** caches and barriers, real flash and NOR times, a power loss, pins, clocks that are too fast, USB, or the ROM. The whole list is in
  [docs/renode.md](../../docs/renode.md#what-a-pass-doesnt-show).

## What follows

The user decided on 2027-01-01 to keep the models (D-107).

- The nightly workflow stays, not required. While its latest run on `main` fails, it keeps one issue, as `faults.yml` does.
- [Design §9](design.md#upkeep-of-the-renode-models) has the upkeep.
- Part 2 runs on the user's PC: the check in WSL, twice.
- The classes in the audit are unchanged. Whether the cases above change is a decision of its own.
