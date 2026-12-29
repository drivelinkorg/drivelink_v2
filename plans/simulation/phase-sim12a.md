# SIM12a — An aux layout in the agent and ROS tests

[Roadmap](roadmap.md#sim12a) · Decisions D-32, D-69 to D-71 · [Evidence bar](design.md#5-evidence-bar).

Built in a cloud session and checked by CI. There is no Part 2: nothing here needs the user's PC, a board or the bench.

**Size:** about 450 changed lines (*estimate*), one PR.

## What is there already (2026-12-29, `7f12867f`)

| Test | Aux part today | Missing |
|---|---|---|
| [`agent_integration.py`](../../host/agent/test/agent_integration.py), `scenario_S_aux_layout` | Adds `bus.sim`, `link.aux`, a servo and a closed-loop motor through the agent, saves, reboots, waits for a cyclic link | Labels, a cut link, recovery |
| [`test_integration.cpp`](../../host/ros/drivelink_hardware/test/test_integration.cpp), `IntegrationAux` | Both wheels follow a velocity on two layouts: raw I/O (`RawAux`) and closed loop (`ClosedLoopAux`) | A cut link, recovery, and every command but velocity |

- `bus.sim` needs no change. `loss_permille` 1000 drops every exchange while the simulated aux keeps running, as a cut wire does.
  `present_mask` 0 is an aux that lost its power; `aux_smoke.py` covers that one.
- `test_integration` takes 89 s of its limit of 300 s, `agent-integration` 101 s.

## What the old cases check, and the counterpart

The old cases are `agent` and `ros` of `host/test/aux_hil_bench.py` (`Bench.remote`, `validate_remote`). `ros` ran `host/test/ros_command_check.py`.

| Old case | Check | Counterpart |
|---|---|---|
| `agent` | The agent reports the right device | Step 1 |
| `agent` | The aux instances are visible by label | Step 1 |
| `agent` | `LinkDown` is active while the link is cut | Step 1 |
| `agent` | `LinkDown` is gone after recovery | Step 1 |
| both | The device is left disarmed | Steps 1 to 3 |
| `ros` | 1: active, disarmed until a claim | Step 3 |
| `ros` | 2: velocity, stop, disarm at release | `ClaimArmsAndVelocityMovesTheAuxPlant` (exists) |
| `ros` | 3, 4, 5, 5b, 6: position, duty, hold without a command, mode switch while armed, lease takeover | Step 3 |
| D-32 | A cut link reported and recovery, in ROS | Step 2 |

The PR description repeats this table with the names of the finished tests; hw_tests T12 relies on it when it removes the two cases.

## Steps

### 1. Agent: visible instances, cut, recovery

Extend `scenario_S_aux_layout`; no new scenario and no second vdev.

- `info` through the agent has the device's ID, and `instances` lists the labels given at `add`, each running.
- While disarmed, set `loss_permille` of the bus to 1000 through the agent. Wait until `diag-entries` shows the node's `LinkDown` as active.
- Set it to 0. Wait until `LinkDown` is no longer active and `params_ready` is 1 again.
- The aux didn't reboot: no `AuxReset` was reported for the node. `status` ends disarmed.
- Item IDs and diagnostic codes come from `items` and `codes` by name, not as new literals.

### 2. ROS: a link cut while armed

A new `TEST_P` of `IntegrationAux`, so it runs on both layouts.

- Harness helpers on the GUI client, in the style of `param()` and `setEnumParam()`: write a number param by label and name, and read the
  diagnostic entry of a labelled instance by the code's name. Describe them in `harness.hpp`.
- Both wheels claimed and tracking, then `loss_permille` 1000 on `aux_bus`:
  - `read()` fails, the component is unconfigured, and the device disarmed with the reason Fault (3), not by the command watchdog;
  - `LinkDown` of `aux0` is active and `LinkLost` has occurred;
  - on the closed-loop layout the simulated outputs go off (`auxOutputsOff`), through the aux's own watchdog, since no frame reaches it.
- Still cut, after ACK_FAULT: configure and activate work, a velocity claim is refused, and the device stays disarmed.
- `loss_permille` 0: `LinkDown` clears, the same component takes a claim, arms, and both wheels track (`expectWheelsTrack`). Release disarms.
- The recovery uses the same `Rm`, as an operator would. It gets a way to clear its recorded failure if it needs one.

### 3. ROS: the other commands on the aux

One more `TEST_P` of `IntegrationAux`, a single run for each layout: disarmed until the claim; position step; duty; a claim without a
command holds; velocity to position while armed without a disarm; the GUI takes the lease, which fails the component and disarms.

- Move steps that the mock tests already have into shared functions, as `expectWheelsTrack` is. The `dup` check refuses copies.
- The tolerances are those of the mock tests where they fit. Where the aux plant differs, take them from measured runs with a margin, and give the
  numbers in the PR. No existing tolerance changes.

### 4. Docs

- `host/ros/drivelink_hardware/README.md`, Tests: the integration test also covers both aux layouts and a cut link.
- `harness.hpp`: the comment on the layouts and helpers.
- Not touched: `aux_hil_bench.py`, its section in `docs/bench.md` and the hw_tests roadmap. T12 owns them, and open PRs edit the script.

### 5. Proof

A temporary workflow, `.github/workflows/sim12a-proof.yml`, in a commit of its own once CI is green, as SIM8 did
(`git show 7d3680c8:.github/workflows/sim8-proof.yml` is the pattern). It runs on a push to this branch, in the images of the `agent` and `ros` jobs.

- **Ten clean runs** of each: `agent-integration` ten times, at most five machines at once; the `IntegrationAux` tests five times on Lyrical and
  five times on Jazzy. gtest reads `GTEST_FILTER` and `GTEST_REPEAT` from the environment, which saves a build for each repeat; check that they
  reach the test through colcon and that the log shows the repeats. All must pass.
- **Four faults,** planted by a step on the CI machine, never in a commit. Each old text must match once, the fault must build, and the named test must
  fail by an assertion after the setup, not by a build error or a time limit of the harness's start. ROS on Lyrical alone.

  | Fault | Place | Must fail |
  |---|---|---|
  | A lost link isn't reported | `mod_aux_link/src/module.cpp`, `report()`: `LinkDown` is only ever cleared | agent and ROS cut test |
  | The report doesn't clear after a recovery | the same line: once the link was up and got lost, `LinkDown` stays | agent and ROS cut test |
  | A loss while armed doesn't disarm | `report()`: `LinkLost` is never raised | ROS cut test |
  | An instance has no label | `core/src/core.cpp`, `makeRecord()`: the label of a `link.aux` stays empty | agent |

  A fault that goes unnoticed is a finding for the user, not a reason to pick an easier one.
- The replacements, the results and the run's link go into the PR. Then the workflow is removed in a commit of its own.
- History: name in the PR what the two old cases found in their runs of 2026-12-06 ([hardware log](../hardware-log.md)), and why no defect of the
  product came from them, or which one the new tests would have caught.

### 6. Review

A subagent with a fresh context runs `/review-pr`. Its findings are fixed in one commit. If a fix changes one of the new tests, step 5 is repeated.

## Gate

The affected CI jobs, `agent` and both `ros` jobs included. No `ci:full`, no bench run.

## Exit criteria

- Each row of the table above has its test, named in the PR.
- The ten clean runs of each test pass, and each planted fault fails the tests named for it.
- The PR names what the tests add to the `agent` and `ros` jobs. `test_integration` stays below 150 s.
- No file under `firmware/`, `protocol/`, `host/vdev/` or `host/agent/src/` differs from `main`, no existing assertion got looser, and the
  temporary workflow is gone.

If a test fails because of a real defect in the firmware, the agent or the plugin, stop and ask the user: this phase plans no product change.
