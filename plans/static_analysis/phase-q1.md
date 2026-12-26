# Q1 — Lint of Python, shell and workflows

The plan for phase Q1 of [Static analysis](roadmap.md#q1--lint-of-python-shell-and-workflows),
agreed on 2026-12-25. Progress, results and the handoff are in the PR description. It
implements design §7 without CodeQL and QML, with D-2, D-3, D-17, D-20 to D-22 and
D-28 to D-31.

**Goal:** a check named `lint` runs ruff, shellcheck, actionlint and zizmor and refuses
suppressions without a rule or a reason. It blocks a PR in CI and runs in `quick`. The
jscpd results no longer go to GitHub code scanning.

**Not in scope:** CodeQL and qmllint (Q6a), formatting rules, type checking, C++ checks.

**Size:** about 1,000 to 1,300 lines, half of them one-line fixes.

## Who does what

| Part | Where | What |
|---|---|---|
| 1 | A cloud session | Steps 1 to 9: all code, fixes and docs |
| 2 | The bench PC, with `/bench-run <pr>` | B0 and B1: Windows and the ESP32-S3 |
| After the merge | The same PC | M1: delete the old jscpd results |

## Starting (Part 1)

- The plan commit is on branch `static_analysis-phase-q1`, which has its draft PR.
  Continue on both. Merge `origin/main` first if it has moved.
- Dependabot's [PR 470](https://github.com/drivelinkorg/drivelink_v2/pull/470) edits every
  workflow file. If it has merged, take it in before step 5. If it is still open, ask the
  user about the order.
- Read [docs/cloud.md](../../docs/cloud.md), [workflow.md](workflow.md), design §1, §2 and
  §7, the [validator README](../../tools/validation/README.md) and the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).
- The model for the wiring is the `dup` check: search for `jscpd` and
  `requirements-dev` to find each place a tool is named.

## What was measured

On Windows at `5068d491`, with ruff 0.17.8, zizmor 1.33.1 and actionlint 1.7.12:

- **ruff** with `F,E9,B` has 196 findings:

  | Rule | Findings | Where |
  |---|---|---|
  | `F401` unused import | 104 | 93 in `host/test/bench/__init__.py` |
  | `B905` `zip()` without `strict=` | 37 | 21 files; `hil/_conformance.py` has 9 |
  | `B023` loop variable in a closure | 35 | `motor_smoke.py` 10, `imu_smoke.py` 5 |
  | `B904` `raise` without `from` | 9 | `ros_command_check.py`, `ros_state_check.py`, `wsl_serial.py` |
  | `B007`, `F541`, `B005`, `B008`, `F841` | 11 | |

- `RUF100` adds 105 markers that suppress nothing, nearly all of them `noqa: E402`.
- **actionlint** has none, without its shellcheck and pyflakes integrations.
- **shellcheck** was not run here, neither on the scripts nor on the `run:` blocks.
- **zizmor** runs offline in 0.4 s, ruff in 0.1 s, actionlint in 0.1 s. `quick` took 25 s
  with `dup` reused.
- **Packages:** all four install with pip on Linux and Windows. `ruff` and `zizmor` are
  wheels for both architectures. `shellcheck-py` has no `arm64` Linux wheel, and
  `actionlint-py` has only a source package: both then download the program from GitHub
  while they install.
- actionlint 1.7.12 refuses `uses: $/...`, the form that zizmor's `self-repository` rule
  asks for (D-29).

## Part 1 — cloud session

Commit at the end of each step. Push at the end of a step or when stopping.

1. **Facts.** Install the four tools at the versions of step 3 in a virtual environment.
   Record in the PR:
   - that `actionlint-py` and `shellcheck-py` install behind the session's proxy, and that
     their packages check the download's hash;
   - shellcheck's findings on the scripts, and through actionlint on the `run:` blocks;
   - whether ruff accepts a reason after the code in `# noqa: F401 (reason)` and
     `# noqa: F401 - reason`.

   If a tool can't be installed in the session, or shellcheck has more than about 150
   findings, stop and ask the user. Tests: none.
2. **`tools/lint.py`,** with no compiler and the standard library only.
   - It takes its files from `git ls-files`, with the untracked ones, as the validator
     README asks. Python: every `.py`. Shell: every `.sh`, and every file with an `sh` or
     `bash` first line (`host/agent/deploy/postinst` and the like). Workflows: `.github/`.
     `vendor/` and `firmware/test/native/third_party/` are left out.
   - It runs the four tools and prints each finding as `file:line: rule: message`, with the
     fix or the document of the rule. actionlint gets shellcheck for the `run:` blocks. A
     tool that crashes or gives output it can't read is a failure, not a pass.
   - **Suppressions** (D-3, D-31): a marker of any tool must name its rules and give a
     reason on the same line, or on the comment line directly above where the tool's
     syntax has no room for one. It covers `noqa`, `ruff:`, `shellcheck disable`,
     `zizmor: ignore`, `type: ignore`, `NOLINT` with its `NEXTLINE` and `BEGIN` forms,
     `cppcheck-suppress`, `qmllint disable` and `#pragma GCC diagnostic ignored`. A marker
     for a whole file fails. The scan reads all first-party source files, not only Python.
   - Options: `--only TOOL`, and paths to look at a few files.
   - Tests in `tools/tests/test_lint.py`, with canned tool output, so they need no tool:
     each parser; a crash; the file selection (a script without a suffix, an untracked
     file, a vendored one); each marker with a rule and reason, without a reason, without
     a rule, and for a whole file; text that only mentions a marker. The test's own
     samples must not trip the scan.
3. **Pins and settings.**
   - `tools/requirements-lint.txt` holds the only pins, and `requirements-dev.txt` includes
     it with `-r`. Its own file, because `dup.yml` keys the embedding model's cache on
     `requirements-dev.txt`. Start from ruff 0.17.8, zizmor 1.33.1, shellcheck-py 0.12.0.1
     and actionlint-py 1.7.12.25.
   - `ruff.toml` at the root: `F`, `E9`, `B`, `RUF100` (D-28), Python 3.11, the two
     excluded folders. No rule is switched off for a file or folder.
   - `.github/zizmor.yml`: `self-repository` off, with the reason (D-29). `lint.py` calls
     zizmor with `--offline`.
   - Discovery: four items in `workspace.py` (`lint.ruff`, `lint.shellcheck`,
     `lint.actionlint`, `lint.zizmor`) with a `DRIVELINK_` variable each, found as
     `dup.jscpd` is. The expected versions are read from `requirements-lint.txt`. A missing
     tool or another version makes the check unavailable, with the install command.
   - Tests: discovery, a wrong version, and that each pin is read from the one file.
4. **Python findings.** Fixed without a change in behaviour:
   - `bench/__init__.py` gets an `__all__`. An import kept for its effect gets a reason.
   - `B905`: `strict=True` where the lengths must be equal, which makes a short list an
     error, and `strict=False` where cutting off is meant. Read each call. In a bench
     script that can't run in CI, use `strict=True` only where the code shows that the
     lengths are equal.
   - `B023`: bind the variable as a default argument. A closure that is only called within
     its own loop pass is right today; if one isn't, it is a bug: tell the user.
   - `B904`: `from error` where the cause helps, otherwise `from None`.
   - The unused `noqa` markers and the three `type: ignore` markers go.
   - Tests: the unit tests nearest to each changed file (`tools/unit_tests.py <file>`, the
     bench library and HIL harness tests). List in the PR each changed file that only runs
     on hardware.
5. **Shell and workflow findings.** Fixed, or suppressed inline with the rule and a reason.
   A quoting fix in a `run:` block keeps the command that runs. zizmor's findings follow
   the [feedback rules](../../docs/agent-workflow.md#feedback): the PR describes the edits,
   and a finding that shows a weakness goes only to the user and into a security report.
   Tests: `validate_tests/test_workflows.py`, and actionlint.
6. **Wiring.**
   - `plan_lint` and the check `lint` in `tools/validation/`, with inputs that cover every
     file it reads (`.github` and the skills' scripts included), and `lint` in `QUICK`.
   - The CI job `lint`: `ubuntu-latest`, Python 3.12, `pip install -r
     tools/requirements-lint.txt` with PyYAML if it is needed, then `validate.py --only
     lint`. It has the `changes` gate, runs on drafts, and is in the `needs` of
     `ci-passed` and in `CI_JOBS`. It uses no CI image (D-30).
   - `doctor.py` for `setup`, `quick`, `cloud` and `all`; `cloud_setup.sh`, which installs
     the tools with pip as it does pyserial; the check list in `.vscode/tasks.json`;
     `requirements-lint.txt` in the paths of `fresh-setup.yml`.
   - Tests: the check's plan and inputs, its CI job, that a change to a `.py`, a `.sh`, a
     script without a suffix, a workflow or a C++ file selects `lint`, the doctor's lines.
     Push once with a deliberate finding of each tool, see the job fail, and revert it.
7. **The jscpd upload** (D-17). Remove the upload step and `security-events: write` from
   the `dup` job. `tools/dup.py` keeps reading jscpd's SARIF file for its keys, and the
   `dup-reports` artifact stays. Update `test_dup_check.py`: no job may write code scanning
   results. Update the places in code_duplication's `design.md` and its D-10 row that
   describe the upload.
8. **Linux setup,** after everything else is green. `tools/setup_linux.sh` gets the profile
   `lint`, which installs the pins of `requirements-lint.txt` through pipx, as `dup` does.
   Any change to this file gives the CI images new tags. Until it is on `main`, CI
   installs the packages in each job and a cloud session has no `host` image, so nothing
   that needs one may still be open. Tests: `--check lint` before and after the install in
   the session, and `test_doctor.py`.
9. **Docs and finish.**
   - `docs/development.md` (`quick`, the check, the job, the toolchain table, the profile,
     the `dup` job), `docs/setup.md` with its marked blocks, `docs/cloud.md`,
     `docs/workspace.example.toml`, the validator README if its text changed, and the
     lines that say what `quick` holds in the root `CLAUDE.md` and
     `docs/agent-workflow.md`.
   - A short section in `docs/development.md` on how to suppress a finding, which
     `lint.py` names in its output.
   - Then `quick`, the push, CI green with the label `ci:affected`, the Validation section
     with `lint`'s time in CI, and the `Feedback:` line. The PR stays a draft for Part 2.

## Part 2 — the bench PC

Run with `/bench-run <pr>` in a session on the PC.

- **B0. Windows.** No board needed. From a fresh worktree of the branch:
  - `python -m pip install -r tools/requirements-dev.txt`, after asking the user, because
    it installs programs;
  - `python tools/doctor.py --for quick` finds the four tools at their pins;
  - `python tools/validate.py --only lint --force` passes from PowerShell and from Git
    Bash, with the same result as in CI;
  - a deliberate finding in a Python file, a shell script and a workflow fails with a
    path and line that can be clicked. Take it out again;
  - `python tools/validate.py quick --force` on `main` and on the branch, one after the
    other. Record both times.
- **B1. ESP32-S3.** `python tools/hil.py run --suite bare` on the unloaded board, under the
  runner's standing approval. It runs the changed bench library, `_conformance.py` and the
  scripts that suite uses. **Pass:** the verdict passes and no case ends in a Python error.
- **Deferred to Q8:** the changed paths that need a motor, a servo, an IMU, the aux boards,
  the fixture or the H723. One row in the [hardware checklist](../hardware-checklist.md)
  names the scripts. Pass: each runs in its suite without a Python error.

Then the PR is marked ready, which runs the ROS, Windows host and package jobs. The first
of these runs the changed ROS scripts.

## After the merge — the bench PC

- **M1. Old results** (D-17). Once the CI run of the merge on `main` has finished, delete the
  jscpd analyses from GitHub code scanning through its REST API. On 2026-12-25 there were
  435, with 1,148 open alerts.
  - It can't be undone: show the user the count and ask right before.
  - Only analyses whose tool is `jscpd` and whose category is `jscpd`. GitHub lets only the
    newest analysis of a set be deleted, and its answer names the next one to delete.
  - Open PRs from before the merge still upload. Repeat it when they have merged or taken
    in `main`.
  - **Pass:** no jscpd analysis and no open jscpd alert is left. Report the result in a
    comment on the PR.

  Q6a depends on it, so it checks that this was done.

## Gate

- The PR selects every job in `amd64`. No `ci:full`: nothing it changes depends on the
  architecture, apart from the setup profile, which no CI job runs.
- `fresh-setup.yml` runs on the PR, because its paths change. It checks the installs and the
  doctor on clean Windows and Linux machines.
- B0 and B1.

## Exit criteria

- `lint` passes on the whole tree, blocks in CI and is part of `quick`.
- Each suppression in the repo names its rule and a reason. Only the rules that D-28 and
  D-29 name are chosen or switched off.
- The pins are in one file. Doctor, the check and CI use the same versions.
- `quick` stays near one minute on the PC, with the times before and after in the PR.
- No job has `security-events: write`, and the duplication gate works as before.
- No change in what a bench or test script does, except a `strict=True` that turns a silent
  mismatch into an error.
