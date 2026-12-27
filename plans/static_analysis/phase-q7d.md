# Q7d — Splits in the ROS packages

The plan for phase Q7d of [Static analysis](roadmap.md#q7d--splits-in-the-ros-packages), agreed on
2026-12-28. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-4, D-5, D-65, D-67 and D-73.

**Goal:** no function of `host/ros` is above the complexity limit of 75, and the limit then blocks there.

**Not in scope:**
- `system.cpp` and `diagnostics.cpp`. Without the macros none of their functions is above the limit, so the code
  for ARM, DISARM, the lease, the lifecycle and the real-time callbacks isn't touched.
- The accepted bugs in `system.cpp`,
  [the lease race](https://github.com/drivelinkorg/drivelink_v2/issues/416) and
  [the refused ARM](https://github.com/drivelinkorg/drivelink_v2/issues/434): they change behaviour and are one-off
  changes of their own.
- Any change to a result, to a message or to which refusal comes first.

**Size:** about 400 to 600 lines, mostly moved. Difficulty 3, importance 5.

## What was measured

At `1389a10c` with clang-tidy 22.1.8 and ROS 2 Lyrical. The logging macros of rclcpp expand to nested code, which
counted at every log line:

| Function | With macros | Without |
|---|---|---|
| Plugin `prepare_command_mode_switch` | 632 | 49 |
| Plugin `on_activate` | 409 | 53 |
| Plugin `on_error` | 247 | below 15 |
| Plugin `armDevice` | 210 | below 15 |
| Plugin `on_configure` | 180 | 46 |
| Plugin `release` | 163 | below 15 |
| Plugin `on_deactivate` | 116 | below 15 |
| Plugin `workerLoop` | 98 | 20 |
| Bringup `tick` | 78 | below 15 |
| Mapping `resolve` | 116 | **116** |

- **Elsewhere the option changes next to nothing.** In four firmware and `hwcaps` files and four files of the GUI,
  the same functions are above 75; `validateLayout` goes from 145 to 143 and the GUI's `main` from 459 to 457.
- **The option** ([documentation](https://releases.llvm.org/22.1.0/tools/clang/tools/extra/docs/clang-tidy/checks/readability/function-cognitive-complexity.html))
  also ignores the arguments of a macro, and a later clang-tidy may change that. The version is pinned (D-58).
- **Tests of `resolve`:** by a gcov run of `test_mapping`, one refusal has no test: a state interface with an empty
  name. The reuse of a slot in a command group can't be reached, because two interfaces on one input are refused
  before.

## Steps

1. **A test on the old code,** in a commit of its own: a state interface with an empty name is refused.
   - Tests: `test_mapping`.
2. **The rule ignores macros:** `readability-function-cognitive-complexity.IgnoreMacros: true` in `.clang-tidy`, with
   the reason (static_analysis/D-73), and a line in [development.md](../../docs/development.md#clang-tidy-toolstidypy).
   - Tests: `clang-tidy-ros` lists `resolve` alone.
3. **`resolve` split** in `mapping.cpp`, which stays pure: the checks of a component's interfaces, the lookup of its
   instance, type and loop, its state signals, its orientation check, its commands with the position hold, the state
   groups with their slots, and the command groups. What the parts share is a small struct or class in the file's
   anonymous namespace. The header doesn't change. The branch that can't be reached moves unchanged, and the PR names
   it.
   - Tests: `test_mapping`, unchanged but for step 1.
4. **The limit blocks:** `host/ros/` leaves `NOT_SPLIT_YET` in `tools/tidy.py`. Tests: `test_tidy.py`.
5. **Docs:** design §6 (the text on the functions above the limit and the row of Q7d), the copies in
   `tools/dup/baseline.yaml` if the gate asks for it.

A split function should end at about 40 or below, so that the next case doesn't pass the limit.

## Gate

- A planted function above 75 in `host/ros` fails `clang-tidy-ros`, and is removed again. It isn't pushed: CI's side of
  the limit was shown in Q7a.
- CI's `ros` job, which runs `test_mapping` and the integration tests on Jazzy and Lyrical. A draft doesn't run it.
- No `ci:full`.

## Bench

None, and no Part 2: nothing needs the PC or a board. Only the pure mapping changes, which the unit tests cover, and
CI runs the plugin against the simulated device.

## Exit criteria

- No function above 75 in `host/ros`, and one there fails the check.
- The new test passes on the old and on the new code, and the existing tests are unchanged.
- `system.cpp`, `diagnostics.cpp` and `mapping.hpp` are unchanged.
