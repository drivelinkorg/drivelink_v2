# Agent feedback — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. When a
phase starts, its detailed plan is made with the user and recorded once in
`phase-<id>.md`, linked from its section here.

Sizes are changed lines of code, tests and docs, without generated outputs.
AF2, AF3 and AF4 can run at the same time once AF1 has merged. AF2 and AF3 both
edit `docs/agent-workflow.md`; the second one to land resolves the conflict.

---

## AF0 — Plan

**Scope:** this folder, the root `CLAUDE.md` row, the docs index, the decision
index and the notes in the CI gate roadmap.

**Depends on:** none.

**Gate:** the affected checks.

---

## AF1 — The command

**Scope:**
- `tools/feedback.py` with `add`, `seen`, `search`, `list`, `show`, `flush` and
  `triage` (design §3 to §5), and a README for it.
- The private data check, the security route and the queue.
- The labels, created by the command when one is missing.
- REST access as a small module that other tools can use.
- The unit and failure tests of design §10.
- The facts design §12 lists as not checked.

**Size:** about 1600 to 2000 lines.

**Depends on:** AF0.

**Plan:** [phase-af1.md](phase-af1.md).

**Gate:** the affected checks, on Linux and Windows. Two test reports on the real
repository, with the user's agreement: one is filed, seen again and closed, the
other is closed as its duplicate.

---

## AF2 — Rules for agents

**Scope:**
- The rules of design §6 in the root `CLAUDE.md` and `docs/agent-workflow.md`,
  with the standing approval of D-3 and its limits.
- One step in `/phase`, `/change`, `/bench-run`, `/promote`, `/initiative` and
  `/guide`; the check in `/review-pr`.
- The `Feedback:` line in the PR description template.

**Size:** about 100 to 200 lines. At most 12 of them in the root `CLAUDE.md`,
which every session reads.

**Depends on:** AF1.

**Plan:** [phase-af2.md](phase-af2.md).

**Gate:** the affected checks. A session that follows the new rules files a
report or writes `none`, without further instructions.

---

## AF3 — Triage and the harvest

**Scope:**
- The `/triage` skill (design §7), its stub and its row in the skills table.
- The harvest (D-12): the descriptions of the 200 PRs of design §1 and the
  memory notes. What is already fixed is dropped, and repeats become one report
  with its sightings.
- The user approves the list before it is filed. Memory notes that hold a lesson
  for every agent are proposed for the agent docs instead.
- A first triage of the result.

**Size:** about 200 to 400 lines; most of the work is reading.

**Depends on:** AF1.

**Gate:** the affected checks. Every harvested report has a verdict.

---

## AF4 — Summary issue

**Scope:**
- `feedback.py report` and `.github/workflows/feedback.yml` (design §8). CI gate G3
  already keeps one issue up to date from CI (`tools/ci_result.py`, `main_issue`, and
  the job `main-issue` in `ci.yml` with its permissions): reuse it.
- **Open, for the user when AF4 is planned:** whether the workflow also adds a
  comment when many reports wait for triage. Editing an issue sends no
  notification; a comment does.

**Size:** about 300 to 500 lines.

**Depends on:** AF1.

**Gate:** the PR's dry run shows the issue text. The first run on `main` creates
the issue.

**Notes from earlier phases:**
- AF2: the `Feedback:` line has the forms of D-31. Count a PR by a line that starts
  with `Feedback:`.
- AF2: `show` takes only issue numbers. After exit code 3 on a security report an
  agent sees just the draft's ID and title before it chooses `seen` or `--new`. Let
  `show` read a draft advisory too.

---

## AF5 — Review

**Scope:**
- About four weeks after AF2 merges, measure D-22 and compare a sample of PRs
  with what they filed.
- Check that accepted items were closed by PRs with `Fixes #n`, and that their
  problems weren't seen again.
- Ask the user which rules, fields or categories to change or remove, and make
  those changes.
- Close the initiative, or plan what is missing.

**Size:** about 100 to 300 lines.

**Depends on:** AF2, AF3 and AF4.

**Gate:** the affected checks. The PR gives the measured figures.
