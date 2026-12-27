# Q7b — Splits in the host library

The plan for phase Q7b of [Static analysis](roadmap.md#q7b--splits-in-the-host-library), agreed on
2026-12-27. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-4, D-5, D-67 and D-68.

**Goal:** no function of `host/libdrivelink` is above the complexity limit of 75, and the limit then
blocks there.

**Not in scope:** any change to a result, a message or its order, to the work that the allocation solver
counts, or to the timing, retry and locking rules of the session and the upload.

**Size:** about 3,000 lines, mostly moved. Difficulty 6, importance 6.

## What was measured

At `d5d388d0`, with clang-tidy 22.1.8 and a gcov run of the library's tests on Windows:

| Function | Complexity | Lines that no test ran |
|---|---|---|
| Solver `compatible` | 204 | 0 of 82 |
| `makeOperations` | 185 | 2 of 127 |
| Solver `checkRootBounds` | 175 | 14 of 141 |
| `allocateConfig` | 144 | 12 of 156 |
| Solver `candidates` | 133 | 0 of 70 |
| Solver `validateFixedFields` | 103 | 17 of 77 |
| `fillParams` | 95 | 6 of 81 |
| Solver `dynamicBoundsOk` | 91 | 1 of 70 |
| `otaUpload` | 90 | 8 of 93 |
| `Session::Impl::receive` | 80 | 6 of 62: the agent's clock event, for the agent's tests on Linux |

Nearly all of these lines are refusals.

## Steps

1. **Tests on the old code,** in a commit of their own, for the lines above: the solver's refusals of fixed
   units and its bounds on timers and pins, the input refusals of `allocateConfig`, unreadable values and
   sources in `fillParams`, a type without a free instance ID, and in `otaUpload` a wrong window, a device that
   isn't ready, a changed state, a busy reply and a reply with the expected offset. A refusal that an earlier
   check makes unreachable moves unchanged, and the PR names it.
2. **The solver by topic.** The `Search` class moves to a private header. The candidates and fixed fields, the
   capacity bounds and the compatibility check get a file each. The search stays in `allocation_solver.cpp`.
   - Tests: the solver cases of `host-unit`, timed before and after.
3. **`allocateConfig`** becomes its input checks, the baseline, the targets, the domains and the solving.
   - Tests: the planning cases of `host-unit`, `host-planning`.
4. **`fillParams` and `makeOperations`** get a function per kind of parameter and per stage of the plan.
   - Tests: the configuration cases of `host-unit`, `host-config-plan`, `host-config-cli`, `host-config-apply`.
5. **`otaUpload`** becomes the preflight, BEGIN, one batch, FINISH and the cleanup after a failure.
   - Tests: the OTA cases of `host-unit`, `host-integration`.
6. **`receive`** gets a function per message type, on the same thread, with the same locks and order.
   - Tests: the session cases of `host-unit`, `host-async`, `host-link`, `host-model`, `host-concurrency`.
7. **The limit blocks:** `host/libdrivelink/` leaves `NOT_SPLIT_YET` in `tools/tidy.py`. Tests: `test_tidy.py`.
8. **Docs:** design, roadmap, the copies in `tools/dup/baseline.yaml`.

A split function should end at about 40 or below, so that the next case doesn't pass the limit.

## Gate

- A planted function above 75 in `host/libdrivelink` fails `tools/tidy.py` on the PC. CI's side of the limit was
  shown in Q7a.
- No `ci:full` and no bench run (D-68).

## Exit criteria

- No function above 75 in `host/libdrivelink`, and one there fails the check.
- The new tests pass on the old and on the new code, and the existing ones are unchanged.
- The solver's tests take no longer than before.
