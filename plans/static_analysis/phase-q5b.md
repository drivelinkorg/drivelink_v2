# Q5b — clang-tidy for the host

The plan for phase Q5b of [Static analysis](roadmap.md#q5b--clang-tidy-for-the-host), agreed on
2026-12-27. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-3, D-5, D-16, D-20, D-22, D-55, D-56, D-58 and D-63 to D-65.

**Goal:** clang-tidy checks every product `.cpp` of `host/`, the ROS packages included, on each pull request
that touches what they read. It starts with no finding, and one command reproduces it on a PC.

**Not in scope:** tests (D-16), a complexity limit that blocks (Q7), a change to the rules of D-55, any change
to what a program does.

**Size:** about 1,000 to 1,300 lines. Difficulty 5, importance 6.

## What was measured

At `3cce4b5d` with clang-tidy 22.1.8 and the profile of Q5a, with a prototype on Q5a's tool:

| Build | Files | CPU time | Findings | Functions over 75 |
|---|---|---|---|---|
| Host superbuild, Linux (GCC 15.2, Qt of Ubuntu 26.04) | 92 | about 1,400 s | 154 | 26 |
| Host superbuild, Windows (Qt's MinGW 13.1), without the agent | 83 | | 131 | 26 |
| ROS Lyrical packages | 3 | about 50 s | 13 | 10 |

- **Configuring is enough:** no product file includes generated Qt code.
- **The time** is the path analyser's: 58 of the 62 s of `connection.cpp`. On GitHub's 4 cores the host
  should take 5 to 6 minutes.
- **`agent.cpp` doesn't compile** under clang: the constructor of `Agent::Impl` is defined where `Device` is
  incomplete.
- **One is a bug:** discovery took the label of a malformed service name. The review found it, and it
  is fixed here with a test. One finding shows on Windows only, three on Linux only.
- **By rule,** host build: unchecked optionals 54, unused results 28 (all of asio, with the error in `ec`),
  empty catches 22, values passed by copy 20, widened multiplications 13, and 17 of eleven other rules.

## Steps

1. **`tools/tidy.py`** gets three sets, each with its builds, folders and named exceptions: `firmware` (as
   today), `host` and `ros`. Files named on the command line choose their set.
   - `host` configures the superbuild, with the GUI, and on Linux with the agent. `ros` configures each package
     of `host/ros` with a CMake include that takes `protocol/`, `hwcaps/` and `libdrivelink` from the
     source, so nothing is compiled or installed.
   - It fails closed as before: a file without a build is an error, but for `host/agent/` on Windows and
     `host/ros/` in the `host` set.
   - The largest files go first, so that one doesn't run alone at the end.
   - Tests: `tools/tests/test_tidy.py`.
2. **Findings,** in commits by rule. A fix changes no behaviour.
   - **Unused results:** `(void)`, as D-32.
   - **Empty catches:** a suppression at each with the reason the error is ignored.
   - **Optionals:** a small edit that shows the check to the tool, or a suppression that names the guard.
   - **Values passed by copy:** a reference where the callee doesn't outlive the caller's value. A callback that
     runs later keeps its copy.
   - Tests: the host or GUI test nearest to each change.
3. **Checks and jobs.** `clang-tidy-host` in the `host` image and `clang-tidy-ros` in the ROS Lyrical image, also
   on drafts and in the `needs` of `ci-passed`. On Windows both run in WSL. Tests:
   `validate_tests/test_tidy_check.py`.
4. **Docs.** `docs/development.md`, the validator README, `docs/cloud.md`, `.vscode/tasks.json`.

**Stop and ask** when a finding turns out to be a live bug, when the host job takes over 10 minutes (D-63), or
when the same CI job still fails after two attempts.

## Gate

- One push with a planted finding in a host file and in a ROS file, where both jobs report theirs, reverted in
  the next commit.
- No `ci:full` and no bench run: no firmware changes.

## Exit criteria

- Both checks pass on the whole tree and block in CI, with their times in the PR.
- The `host` set has no finding on Windows either, run by hand.
- Every product `.cpp` under `host/` is analysed.
- Each suppression names its rule and a reason.
