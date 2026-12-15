# Workspace portability — Roadmap

How the [design](design.md) gets built: phases P1 to P4, each one PR into
`main`, **all implemented by an AI agent** ([W-9](design.md#2-decisions)).
P1 to P3 run in cloud agent sessions and are proven by CI. Tarun's PC comes
in only at P4, the last phase, once every cloud phase is merged: P4 is the
runs that need his PC or the bench, plus fixing whatever fails there
([W-8](design.md#2-decisions)). The phase table is in
[status.md](status.md), the decisions in [design §2](design.md#2-decisions),
and each phase's progress, results and handoff in its PR description. Notes
for a later phase go in that phase's section below.

This file gives each phase its **scope**, **gate** and **dependencies**.
When a phase starts, the agent writes its detailed plan once in
`phase-<id>.md` in this folder, linked from its section here, in that
phase's own PR.

## Who does what

- **The agent** (one session per phase, started fresh): reads, plans,
  writes the code, tests and docs, pushes, opens and updates the draft PR,
  runs the checks, fixes failures, has a separate reviewer agent review the
  PR and fixes what it finds, writes the handoff, and merges once CI
  passes (Tarun handed review and merging over on 2026-12-14). It asks
  Tarun only for the choices listed below.
- **Tarun:** answers the agent's questions and starts the next phase's
  session. In P4 he also does the physical bench
  steps (board disarmed, motor and driver supply off) when the agent asks.
- **The agent asks Tarun before:** a choice that changes a decision in
  design §2 or a phase's scope; anything that installs or changes settings
  on his PC; and flashing or any other bench step.
  Everything else it settles itself and records in the PR description.

---

## Workflow

1. **Start.** Tarun starts a cloud agent session for the phase (P4: an
   agent session on his PC). The agent branches
   `workspace_portability-phase-<id>` from the latest `origin/main`.
   **P1 alone** branches from `workspace_portability` instead, so this plan
   (design, roadmap, status) reaches `main` with P1's PR; the
   `workspace_portability` branch is deleted once P1 merges. Then it reads
   only:
   1. the phase's row in [status.md](status.md) and the rows it depends on;
   2. this phase's section below, with its notes, and the Continuity
      section;
   3. the sections of the [design](design.md) it implements and the
      decisions that bear on it;
   4. the PR descriptions of the phases it builds on;
   5. every `CLAUDE.md` on the paths the phase touches.

   A phase that needs an earlier phase's code starts only after that phase
   is merged.
2. **Plan.** Before any code, the agent writes `phase-<id>.md`: files,
   ordered steps with the tests for each, the gate and exit criteria, and
   any open choice with its recommendation. It pushes the branch, opens a
   **draft PR** (its description is the phase's record from then on) and
   asks Tarun only the open choices that need him (see Who does what). If
   there are none, it goes straight on.
3. **Build.** The agent implements step by step. Tests land with the code
   they test; the resolver and the doctor get unit tests in `tools/tests/`
   (run by the `gen` check). Affected READMEs and docs are updated in the
   same PR. Progress is ticked in the PR description, not in the repo.
4. **Check.** CI is the gate: the draft PR runs it, with the `ci:full`
   label when a full run is needed. The agent iterates in the cloud with
   `--only` and `quick` on the checks Linux can run, at zero warnings, and
   fixes CI failures itself. The root `CLAUDE.md` asks for changed Windows
   checks to run once locally on Windows; in P1 to P3 that run is
   **deferred to P4** (W-8). Each of those PRs says so, and adds the checks
   it changed to the P4 section below in the same PR.
5. **Close.** The agent writes the validation results and the handoff into
   the PR description, sets the status row to `merged` in the last
   commit, has a separate reviewer agent review the PR, fixes what it
   finds, marks the PR ready, and merges it once CI passes. Then the next
   phase starts.

Design changes found along the way are made in [design.md](design.md) in
the same PR and named in the PR description.

## Continuity

- **Inside a phase.** The draft PR's description holds the step list,
  ticked as steps finish, and says what is half done when a session stops.
  Cloud sessions can end at any time, so the agent commits and pushes after
  every step, and a session that stops mid-step commits its work in
  progress (never a stash) and pushes it. A new session picks up from the
  PR description and the branch alone. `phase-<id>.md` changes only if the user agrees a
  change to the plan.
- **Across phases.** The PR description's handoff tells later phases what
  they can use, known limits and deviations from the design. A note for a
  specific later phase goes in that phase's section below, in the PR that
  learned it.
- **All phases.**
  - Today's paths stay the defaults: CI's `windows-qt` action installs to
    `C:/Qt`, and Tarun's PC must keep building after each of P1 to P3 with
    nothing added on his side (W-8). His `workspace.local.toml` arrives in
    P4.
  - The 13 `AGENTS.md` symlinks stay (W-3); don't replace them.
  - Nothing in the repo may be named `aux`, with or without an extension:
    Windows reserves the name.
  - Other work also PRs into `main` and touches `tools/validation/`,
    `tools/bench_fw.py`, `.vscode/` and `docs/development.md`; expect
    conflicts there and rebase onto the latest `main`.

---

## P1 — Toolchain locations and the doctor

Design §3 and §4. No dependencies. Plan: [phase-p1.md](phase-p1.md).

- `tools/validation/workspace.py`: the resolver (variable, then
  `workspace.local.toml`, then detection), with version checks for Qt
  6.12.0, MinGW GCC 13.1.0, ESP-IDF v5.5.2 and MSYS2 GCC 16.
- `config.py` loses its fixed toolchain paths; `toolchains.py`, `plans.py`,
  `dev.py`, `package_win.py` and `host/test/install_smoke.py` use the
  resolver.
- The resolver reads `esp_idf.tools_path` and `esp_idf.python` from the
  local file, and the doctor prints those lines for the known ESP-IDF
  failure. `toolchains.py` **keeps** forcing `IDF_TOOLS_PATH` and the
  Python 3.11.2 folder for now; that moves to P4.
- `CMakePresets.json` keeps today's paths as defaults; `validate.py` and
  `dev.py` pass `-DCMAKE_CXX_COMPILER`, `-DCMAKE_PREFIX_PATH` and `PATH`
  when the resolver finds Qt elsewhere.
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
  - In the cloud: the resolver's unit tests (variable, local file and
    detection order, version checks), and `doctor.py --for quick` on Linux.
  - In CI: a step (or a unit test) where a Qt variable points at a missing
    folder and `host-win` stops with the doctor's fix line.
  - Deferred to P4: the run on Tarun's PC.

## P2 — Developer tools and the bench

Design §4 (repository and bench checks) and §5. Depends on P1. Plan:
[phase-p2.md](phase-p2.md).

- `bench_fw.py --port` and `dev.py --endpoint` accept `auto`, the new
  default, resolved from `bench.local.toml` by USB serial; no COM3 default
  left in code.
- `.vscode/tasks.json`: `flashPort` and `boardPort` default to `auto`; the
  six host problem matchers get a `linux` override for `build/linux`.
- `tools/doctor.py` gains the `AGENTS.md` symlink check and `--for bench`
  (inventory parses, ports resolve, lock path).
- `docs/bench.md`: COM3, COM4 and COM5 become this desk's example; ports
  come from the inventory.
- **Gate:**
  - CI: `gen` and `hil-unit`.
  - In the cloud: unit tests for `auto` against a fake inventory (one
    match, no match, two matches); `doctor.py --for bench` against that
    fake inventory; on a clone with `core.symlinks=false`, the doctor
    flags the `AGENTS.md` files.
  - Deferred to P4: the board, the VS Code tasks and `launch.json`.

## P3 — Setup guide and the fresh-setup job

Design §6. Depends on P1; can run beside P2, but its guide should describe
P2's `auto` ports once P2 merges. Plan: [phase-p3.md](phase-p3.md).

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

## P4 — On Tarun's PC and the bench

Design §3 (ESP-IDF workarounds) and §5 (JTAG). Depends on P1, P2 and P3,
all merged: P4 starts only when every cloud phase is finished. The last
phase, and the only one that needs Tarun's PC or the bench (W-8). An agent
session on his PC does the work (W-9); Tarun starts it, okays the steps
that change his PC, and does the physical bench steps. Branch
`workspace_portability-phase-p4` from `main`.

- **His local file.** Write his gitignored `workspace.local.toml` from the
  doctor's suggestions, with `esp_idf.tools_path` and `esp_idf.python` for
  this PC's known ESP-IDF failure.
- **Workarounds leave the code.** `toolchains.py` stops forcing
  `IDF_TOOLS_PATH` and the Python 3.11.2 folder. Done in the same sitting
  as the local file, so his PC never runs a day without them.
- **JTAG.** `.vscode/launch.json` takes GDB through a setting (design §5).
  First confirm the C/C++ extension reads `${config:...}` in
  `miDebuggerPath`; if not, keep the pinned path and have the doctor check
  it.
- **Every deferred local run** on Windows: `doctor.py --for all`,
  `validate.py quick`, and `--only fw-s3`, `host-win`, `installer` and
  `native`; in WSL, `host-linux`. Plus the checks P1 to P3 added below.
- **The bench.** "Firmware flash" and "GUI on board" VS Code tasks with
  `auto` reach the board through `bench.local.toml`; `doctor.py --for
  bench` passes on the real inventory. Flashing follows the bench rules
  (board disarmed, motor and driver supply off) and gets a hardware log
  row.
- **Fixes.** When a run fails, the agent finds the cause, fixes it in this
  PR and reruns until the gate passes. A fix that changes a decision or
  goes well past this plan gets Tarun's okay first, or becomes a new issue
  if he prefers.
- **Gate:**
  - On Tarun's PC: every run above passes, at zero warnings, after the
    workarounds left the code.
  - CI: `gen`, plus `fw-s3` if `toolchains.py` changed.
  - Then issue #110 can be closed.

Checks deferred here by earlier phases (each PR adds its own lines):

- P1: `doctor.py --for all`, `validate.py quick`, `--only fw-s3`,
  `host-win`, `installer`, `native`; WSL `host-linux`. Also: native and
  aux-native now refuse an MSYS2 GCC other than major 16, so check his
  version first; if his `IDF_TOOLS_PATH` variable is set globally it comes
  before the local file's `esp_idf.tools_path` (the doctor says to clear
  it); `doctor.py --write-presets` and the `windows-mingw-local` preset in
  VS Code; the first `validate.py` run after P1 reruns checks once (the
  pass cache now keys on toolchain folders).
- P2: flash and GUI-on-board with `auto`; `doctor.py --for bench`. Also:
  the "Host build" problem matcher on Linux (`build/linux`), and
  `doctor.py --for all` with his `bench.local.toml` and the board plugged
  in (it only informs when the board is unplugged).
- P3: follow `docs/setup.md` against his PC and note anything it gets
  wrong.
