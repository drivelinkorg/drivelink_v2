# Validator (`tools/validation/`)

The code behind `tools/validate.py`: the one list of checks, used locally and by
CI. What each check runs, the modes, concurrency, caches and reports are in
[development.md](../../docs/development.md#validation-toolsvalidatepy). Standard
library only (PyYAML and other tools belong to the checks that need them).

```bash
python tools/validate.py --list
python tools/validate.py quick                    # before a push
python tools/validate.py affected                 # what CI would select, run here
python tools/validate.py --only tools             # includes the validator's own tests
python tools/validate.py --affected origin/main   # the selection as JSON, for CI
```

## Inputs and outputs

- **In:** the checkout (git and the files on disk), the machine's
  [toolchain settings](../../docs/development.md#toolchain-locations), and the
  environment CI sets (`CI`, `GITHUB_ACTIONS`, `DRIVELINK_*`).
- **Out, in `build/validate/`:** `<check>.log`, `summary.txt`, `summary.json`
  ([format](../../docs/development.md#json-report-schema-version-1)) and
  `state.json`. Shared passes are in the git common directory.
- **For CI:** `--affected`, `--ci-images` and `--deps-key` print what the
  `changes` job of `ci.yml` reads.
- It never flashes a board or opens a serial port.

## Module map

Each module imports only modules above it, `config` aside (all use it).

| Module | Holds |
|---|---|
| `config.py` | Paths, constants, the exceptions (`Unavailable`, `Failed`) and the `Step`, `Check`, `CiJob` and `CiImage` dataclasses |
| `workspace.py` | Where this PC's tools are: each item's lookup order, checks and fix line. Also used by `doctor.py`, `devenv.py`, the packagers and the bench tools |
| `toolchains.py` | The environments: ESP-IDF, Arm GNU, Pico SDK, Qt, UCRT64, WSL, Docker, `ccache` and the FetchContent cache |
| `plans.py` | One `plan_*` per check: `(jobs) -> [Step]`, or `Unavailable` with the fix when a tool is missing |
| `checks.py` | `CHECKS`, the registry: each check's plan, inputs, locks, order and toolchain; `select` picks a mode's checks |
| `state.py` | Git queries, input fingerprints, the shared pass cache and per-worktree state, with locks and atomic writes |
| `pathspecs.py` | Git pathspec matching in Python, so `--affected` runs one git process |
| `ci_affected.py` | `CI_JOBS`, `CI_MATRICES` and the selection of checks and jobs from a diff |
| `ci_images.py` | The tags of the prebuilt GHCR images and the lookup of missing ones |
| `report.py` | Console lines, the text and JSON reports, the GitHub job summary |
| `slots.py` | The build slots shared by every run on the PC |
| `containers.py` | Runs a check in its CI image on a Linux machine without the toolchain ([cloud sessions](../../docs/cloud.md#cis-images)) |
| `runner.py` | Runs a check's steps: output to a file, the warning scan, the one retry of a compiler crash |
| `scheduler.py` | Resolves reuse or run per check, then the serial and the concurrent scheduler |
| `cli.py` | The arguments and the run as a whole |

## What to change where

| Change | Where |
|---|---|
| What a check runs | Its `plan_*` in `plans.py`. Mark a compile step `kind='build'` and `warning_free=True` |
| When a check runs again, or on which changes CI runs it | Its `inputs` in `checks.py`. Leaving a path out makes a stale pass count, so list every folder it reads. `.claude/`, `.agents/`, `.github/` and `plans/` count only when `reads_also` names them. A check that takes its files from `git ls-files` also lists the untracked ones (`--others --exclude-standard`): the pass is reused after the commit. Where a result depends on more than files, `reusable=False` runs the check each time |
| Checks that share a folder, or need another's output | `locks`; `after` and `artifacts_dir` |
| A tool's location or version | An `Item` in `workspace.py` (with its rows in development.md and `docs/workspace.example.toml`), its environment in `toolchains.py` |
| What the clang-tidy checks analyse | `AREAS` in [`tools/tidy.py`](../tidy.py), which takes the `configure` steps from `plans.py` |
| A CI job, its needs, its architectures or whether a draft runs it | `ci.yml` (`needs` of `ci-passed` too) together with `CI_JOBS` (`draft`) or `CI_MATRICES` |

A change here, to `tools/validate.py`, `tools/ci.Dockerfile` or `.github/`
selects every CI job on a pull request. Locally it selects `gen` and `tools`.

### Adding a check

1. Add one `plan_*` and one `Check` entry in `CHECKS`.
2. Add its name to the CI job that has its toolchain, in `ci.yml` and in that
   job's `CI_JOBS` entry. A new job also gets the `changes` gate
   ([CI](../../docs/development.md#ci-githubworkflowsciyml-and-githubworkflowsdocsyml)).
3. Add its row to the table in
   [development.md](../../docs/development.md#checks) and its name to the `check`
   list of `.vscode/tasks.json`.

A check with `nightly=True`, which a weekly one has too, runs only when `--only` names it: `affected`, `full` and `ci.yml`
leave it out (static_analysis/D-43). Instead of step 2, add it to its own workflow, as
[sanitizers.yml](../../.github/workflows/sanitizers.yml) and
[codeql.yml](../../.github/workflows/codeql.yml) do.

## Tests

`tools/tests/validate_tests/`, one file per area, with no toolchain needed:

```bash
python tools/unit_tests.py validate_tests
```

They fail when `CI_JOBS` and `ci.yml` disagree, and compare `pathspecs.py` with
git's own matching. The `tools` check runs them with the other script tests, on Linux and Windows in
CI.
