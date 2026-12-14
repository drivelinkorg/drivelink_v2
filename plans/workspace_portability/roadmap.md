# Workspace portability — Roadmap

How the [design](design.md) gets built: phases P1 to P3, each one PR into
`main`. The phase table is in [status.md](status.md), the decisions in
[design §2](design.md#2-decisions), and each phase's progress, results and
handoff in its PR description. Notes for a later phase go in that phase's
section below.

This file gives each phase its **scope**, **gate** and **dependencies**.
When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from its section here, in
that phase's own PR.

---

## Workflow

1. **Start.** Branch `workspace_portability-phase-<id>` from the latest
   `origin/main`. **P1 alone** branches from `workspace_portability`
   instead, so this plan (design, roadmap, status) reaches `main` with P1's
   PR; the `workspace_portability` branch is deleted once P1 merges. Then
   read only:
   1. the phase's row in [status.md](status.md) and the rows it depends on;
   2. this phase's section below, with its notes, and the Continuity
      section;
   3. the sections of the [design](design.md) it implements and the
      decisions that bear on it;
   4. the PR descriptions of the phases it builds on;
   5. every `CLAUDE.md` on the paths the phase touches.

   A phase that needs an earlier phase's code starts only after that phase
   is merged.
2. **Plan with the user.** Before any code, agree the phase's detailed plan,
   a few questions at a time, with options and a recommendation. Record it
   once in `phase-<id>.md`: files, ordered steps with the tests for each,
   the gate and exit criteria. Then push the branch and open a **draft
   PR**: its description is the phase's record from then on.
3. **Build.** Implement step by step. Tests land with the code they test;
   the resolver and the doctor get unit tests in `tools/tests/` (run by the
   `gen` check). Affected READMEs and docs are updated in the same PR.
   Progress is ticked in the PR description, not in the repo.
4. **Check.** CI is the gate (the `ci:full` label when a full run is
   needed); iterate locally with `--only` and `quick`, at zero warnings.
   Each phase changes Windows tooling, so run its changed checks once
   locally on Windows, as the root `CLAUDE.md` requires, and name in the PR
   what ran locally and what is left to CI.
5. **Close.** Write the validation results and the handoff into the PR
   description, set the status row to `in review` in the last commit, and
   mark the PR ready for review. Stop for the user before the next phase.

Design changes found along the way are made in [design.md](design.md) in
the same PR and named in the PR description.

## Continuity

- **Inside a phase.** The draft PR's description holds the step list,
  ticked as steps finish, and says what is half done when a session stops.
  A session that stops mid-step commits its work in progress (never a
  stash) and pushes it. `phase-<id>.md` changes only if the user agrees a
  change to the plan.
- **Across phases.** The PR description's handoff tells later phases what
  they can use, known limits and deviations from the design. A note for a
  specific later phase goes in that phase's section below, in the PR that
  learned it.
- **All phases.**
  - Today's paths stay the defaults: CI's `windows-qt` action installs to
    `C:/Qt`, and Tarun's PC must keep building with at most a
    `workspace.local.toml` added.
  - The 13 `AGENTS.md` symlinks stay (W-3); don't replace them.
  - Nothing in the repo may be named `aux`, with or without an extension:
    Windows reserves the name.
  - Other work also PRs into `main` and touches `tools/validation/`,
    `tools/bench_fw.py`, `.vscode/` and `docs/development.md`; expect
    conflicts there and rebase onto the latest `main`.

---

## P1 — Toolchain locations and the doctor

Design §3 and §4. No dependencies.

- `tools/validation/workspace.py`: the resolver (variable, then
  `workspace.local.toml`, then detection), with version checks for Qt
  6.12.0, MinGW GCC 13.1.0, ESP-IDF v5.5.2 and MSYS2 GCC 16.
- `config.py` loses its fixed toolchain paths; `toolchains.py`, `plans.py`,
  `dev.py`, `package_win.py` and `host/test/install_smoke.py` use the
  resolver.
- `toolchains.py` stops forcing `IDF_TOOLS_PATH` and the Python 3.11.2
  folder; the doctor prints the local file lines for that known failure.
- `CMakePresets.json`: the Windows presets read `$env{DRIVELINK_QT_ROOT}`
  and `$env{DRIVELINK_QT_TOOLS}`; `validate.py` and `dev.py` set them.
- `.github/actions/windows-qt` exports both variables.
- `tools/doctor.py` with `--for quick|fw|host|all`, `--json` and
  `--write-presets`; `.gitignore` gains `workspace.local.toml` and
  `host/superbuild/CMakeUserPresets.json`; template
  `docs/workspace.example.toml`.
- Check whether `validate.py`'s pass cache keys on toolchain paths; add them
  if not.
- `host/gui/README.md` and `docs/development.md` lose the fixed `C:\Qt`
  path lines in favour of the doctor.
- **Gate:**
  - CI: `gen`, `native`, `host-win`, `installer` and `host-linux` (the
    `ci:full` label, since the change reaches every toolchain).
  - Locally on Windows (Tarun's PC, with his `workspace.local.toml`):
    `doctor.py --for all`, `validate.py quick` and `--only fw-s3` pass.
  - A Qt variable pointing at a missing folder stops `host-win` with the
    doctor's fix line.

## P2 — Developer tools and the bench

Design §4 (repository and bench checks) and §5. Depends on P1.

- `bench_fw.py --port` and `dev.py --endpoint` accept `auto`, the new
  default, resolved from `bench.local.toml` by USB serial; no COM3 default
  left in code.
- `.vscode/tasks.json`: `flashPort` and `boardPort` default to `auto`; the
  six host problem matchers get a `linux` override for `build/linux`.
- `.vscode/launch.json`: GDB from the ESP-IDF environment through a
  setting (design §5); first confirm the C/C++ extension reads
  `${config:...}` in `miDebuggerPath`, else keep the pinned path and have
  the doctor check it.
- `tools/doctor.py` gains the `AGENTS.md` symlink check and `--for bench`
  (inventory parses, ports resolve, lock path).
- `docs/bench.md`: COM3, COM4 and COM5 become this desk's example; ports
  come from the inventory.
- **Gate:**
  - CI: `gen` and `hil-unit`.
  - Locally on Windows: "Firmware flash" and "GUI on board" tasks with
    `auto` reach the board through `bench.local.toml`; `doctor.py --for
    bench` passes. Flashing follows the bench rules (board disarmed, motor
    and driver supply off) and gets a hardware log row.
  - On a clone with `core.symlinks=false`, the doctor flags the
    `AGENTS.md` files.

## P3 — Setup guide and the fresh-setup job

Design §6. Depends on P1; can run beside P2, but its guide should describe
P2's `auto` ports once P2 merges.

- `docs/setup.md`, "Set up a new PC", for Windows with WSL and for native
  Linux, ending with `doctor.py --for all`. `docs/development.md` links to
  it; its "On this machine" block becomes a troubleshooting note.
- `tools/requirements-dev.txt` (pytest, pyserial, PyYAML), `guide/.nvmrc`
  and an `engines` entry in `guide/package.json` for Node 22.
- `.github/workflows/fresh-setup.yml`, weekly and on `workflow_dispatch`,
  no repository caches: `windows-2025` with Qt, MSYS2 and ESP-IDF in
  non-default folders and a `workspace.local.toml`; `ubuntu:26.04` with
  detection only. Both run `doctor.py --for all`, `validate.py quick` and
  `validate.py --only fw-s3`, using the commands in `docs/setup.md`.
- If the weekly Windows ESP-IDF install takes too long, split it into a
  monthly run and say so in the PR.
- **Gate:**
  - CI: `guide` (if the guide's files change) and `gen`.
  - Two dispatched `fresh-setup` runs pass on both runners, linked in the
    PR.
