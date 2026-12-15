# Phase P3: setup guide and the fresh-setup job

Design [§6](design.md#6-setup-guide-and-proof-w-4). Depends on P1 and P2
(merged). Branch `workspace_portability-phase-p3`.

## Files

| File | Change |
|---|---|
| `docs/setup.md` (new) | "Set up a new PC": Windows with WSL and native Linux, ending with `doctor.py --for all`; a troubleshooting section |
| `tools/setup_steps.py` (new) | Prints the guide's marked code blocks for one OS as one script, for the workflow |
| `tools/requirements-dev.txt` (new) | pytest, pyserial, PyYAML, pinned (pytest as CI pins it) |
| `guide/.nvmrc`, `guide/package.json`, `guide/package-lock.json` | Node 22 |
| `docs/development.md` | Links to the guide; its "On this machine" block becomes a troubleshooting note |
| `.github/workflows/fresh-setup.yml` (new) | Weekly, on `workflow_dispatch`, and on pull requests that change the guide or the workflow |
| Tests | `tools/tests/test_setup_steps.py` |

## Steps

1. **Guide.** Every command the workflow runs is in a fence that names its
   OS and block, like `powershell setup-windows qt`; blocks a runner can't
   run (cloning, WSL, optional tools) have a plain fence.
2. **Extractor.** `setup_steps.py windows|linux [--only] [--skip]`, with a
   stop-on-error header. Tests: parsing, the guide's block names, the
   workflow's names exist, the aqt, pytest and Node pins match CI.
3. **Version files and the development doc.**
4. **Workflow.** Windows: step 2's folders replaced by folders under
   `C:\dlfresh`, so only `workspace.local.toml` can find the tools; then the
   doctor and the guide's checks. Ubuntu 26.04 container: the Linux blocks,
   detection only.
5. **Runs.** Two passing runs on both runners, linked in the PR.

## Gate

- CI: `gen` (runs the new tests) and `guide`.
- Two `fresh-setup` runs pass on both runners.
- Deferred to P4: follow `docs/setup.md` on Tarun's PC as a check of the
  Windows steps that need a desktop (Developer Mode, WSL).

## Choices settled

- **The workflow also runs on pull requests** that change `docs/setup.md`,
  `tools/setup_steps.py`, `tools/requirements-dev.txt` or the workflow.
  `workflow_dispatch` only works once the file is on `main`, so this is how
  this PR gets its runs, and later guide changes get tested before they
  merge. Named as a design change.
- **The Windows doctor run allows the WSL line to fail.** Hosted runners
  can't run WSL (design §8), so the workflow reads `doctor.py --json` and
  fails on any other `missing` or `wrong` line.
- **Linux takes pyserial from Ubuntu** (`python3-serial`), since Ubuntu's
  Python refuses `pip install` outside a virtual environment;
  `requirements-dev.txt` is for Windows and virtual environments.
- **MSYS2 is unpacked from its base archive** rather than its installer,
  so the same commands work for a reader and a runner.
