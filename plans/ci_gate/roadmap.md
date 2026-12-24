# CI gate — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. When a
phase starts, its detailed plan is made with the user and recorded once in
`phase-<id>.md`, linked from its section here.

Sizes are changed lines of code, tests and docs, without generated outputs.
G1 and G2 can run at the same time, and so can G3 and G4 once theirs have
merged.

---

## G0 — Plan

**Scope:** this folder, the root `CLAUDE.md` row and the decision index.

**Depends on:** none.

**Gate:** the affected checks.

---

## G1 — Rules, `quick`, single tests and the tool tests

**Scope:**
- The rules of design §2 in the root `CLAUDE.md`, `docs/agent-workflow.md`,
  `docs/development.md`, the skills and the other files that name the commands.
  The local Windows rule goes (D-10), also from the other initiatives'
  `workflow.md`.
- `quick` as design §4 describes. `affected` and `full` stay (D-12); the VS Code
  tasks and `doctor.py` follow.
- The `native test` and `aux-native test` commands, and `host test` building
  only its target and failing on no match (design §3).
- The split of `gen`, the `tools` check with its inputs and parallel runner, and
  its Linux and Windows CI jobs.
- The wait for the test lock in the validation report.

**Size:** about 1000 to 1500 lines.

**Depends on:** G0.

**Gate:** the PR selects every job. It records the times of `quick`, `gen` and
`tools` before and after, on Windows and in CI.

**Plan:** [phase-g1.md](phase-g1.md).

---

## G2 — Reliable Windows host tests

**Scope:**
- Reproduce, explain and fix the four failures of design §6 (D-7).
- Look for the same cause in the other host tests and fix it there too.
- The 20 clean runs of D-8.

**Size:** about 300 to 1000 lines, uncertain until the causes are known.

**Depends on:** G0.

**Gate:** 20 runs of the Windows test stage with no failure, linked from the PR.

**Plan:** [phase-g2.md](phase-g2.md).

---

## G3 — Draft and ready CI, shorter runs, red `main`

**Scope:**
- The stages of design §5: the `ready_for_review` trigger, the selection, the
  `ci:affected` label, and their tests.
- `host-hil-vdev` split into parts that run beside each other.
- The guide screenshots out of the Linux host job for PRs that don't need them.
- The tracking issue for a red `main` (D-11).
- `docs/development.md` and the skills that create or finish a PR.
- **Open, for the user when G3 is planned:** whether `main` requires CI to pass
  before a merge (design §5). Proposed: a last job that passes only if every
  selected job passed, which the user makes required in the repo settings. The
  alternative is no rule, as today.

**Size:** about 600 to 1000 lines.

**Depends on:** G1 (the same validator and workflow files), G2 (the split must
not hide a flaky test).

**Gate:** the PR selects every job. It shows one run in each stage and compares
the times with the targets. The issue is tried on a test run before the merge.

**Notes from earlier phases:**
- [Agent feedback](../agent_feedback/roadmap.md) AF4 also adds a workflow that
  keeps one issue up to date. Whichever phase lands second reuses the other's
  code.

---

## G4 — Cloud sessions

**Scope:**
- First, a trial in a real cloud session of what design §7 read in the docs. If a
  fact is wrong, the design changes before any code.
- `tools/cloud_setup.sh` and the `doctor.py` goal.
- Linux checks and single tests in the CI images.
- REST in the skills and `tools/phases.py`, and the way to mark a PR ready.
- The guide check with the installed Chrome, if the trial shows it works.
- The `test_ccache` failure.
- A short setup page for cloud sessions under `docs/`.

**Size:** about 700 to 1200 lines.

**Depends on:** G1 (`quick` and the single-test commands).

**Gate:** in a cloud session: `quick`, one `native` test, one Linux host test and
an H723 build pass, and a PR is opened and updated.

**Notes from earlier phases:**
- [Agent feedback](../agent_feedback/roadmap.md) AF1 adds a small REST module for
  GitHub. If it has merged, use it for `tools/phases.py`; otherwise AF1 uses this
  phase's.
- The trial also checks whether a cloud session can create an issue, and a draft
  security advisory with harmless test text, both closed afterwards
  (agent_feedback/D-29). Ask the user before creating either.
