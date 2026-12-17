# Code duplication — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

Only X1a and X1b are planned now. The reduction phases are planned after
X1b has merged, from a deep run dispatched on `main` (D-16, design §11).
X2's plan commit replaces the "X2 onwards" section below with one section
per reduction phase.

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from its section here, in
that phase's own PR. Every phase has a Part 1 (cloud) and a Part 2 (the
user's PC) (D-15, [workflow](workflow.md#parts)).

---

## X1a — The tool and the PR gate

**Scope:**
- Settle the X1a facts in design §12 with a run on this repo, and record
  them. Ask any choice they raise as a decision (D-18 onward), including
  the minimum size, with the counts for each size tried.
- jscpd 5.4.4 in `tools/requirements-dev.txt`. Add an install step to
  `tools/setup_linux.sh` and the CI images, and a version check to
  `tools/doctor.py` (drivelink-tooling skill).
- `tools/dup/`: `jscpd.json`, `components.yaml`, the first `baseline.json`
  and `accepted.yaml` (today's copies as `existing`) (design §2–§5).
- `tools/dup.py`:
  - `gate`, `nightly` and `deep` levels, with the same settings locally
    and in CI;
  - `update`;
  - the baseline/`accepted.yaml` match and the stale-entry failure;
  - component tags;
  - the agent report (`ai` text and `dup-report.json`) and the Markdown
    summary (design §7).
- The `dup` check in `tools/validation/checks.py` and `plans.py`. Its CI
  job uploads the SARIF and writes the job summary.
- `docs/development.md`: the gate, the commands, how the baseline and
  `accepted.yaml` change, and the policy on acceptable duplication
  (design §6). The `tools/dup/` README.
- pytest tests on canned jscpd output, covering:
  - component tagging;
  - the baseline/`accepted.yaml` match (new, stale, missing entry, orphan
    entry);
  - `update`;
  - both reports.
- The PR's handoff gives the first gate report (exact and renamed copies)
  per component.

**Part 1 (cloud):** everything above except the Windows steps. Linux
install, tests, and the gate run on Linux.

**Part 2 (PC):**
- `pip install -r tools/requirements-dev.txt` and `tools/doctor.py` on
  Windows;
- `python tools/validate.py --only dup` once on Windows;
- check that the report paths and the SARIF look right from Windows.

**Depends on:** nothing.

**Gate:** `ci:full` (a new check, the CI images and setup change). The
Windows run in Part 2. No bench.

---

## X1b — Scheduled runs, tracking issue, MCP and skills

**Scope:**
- Settle the X1b facts in design §12.
- `.github/workflows/dup.yml` (design §8):
  - nightly and weekly runs on `main`, plus `workflow_dispatch`;
  - the nightly level (near-miss) and the deep level (semantic, with the
    model cached, and `--history`);
  - the HTML report and the reports as artifacts, and job summaries;
  - the expired-temporary-entry list;
  - the tracking-issue update on `main`, and a dry run on branches.
- The jscpd MCP server in the repo's agent MCP configs (design §9).
- jscpd's five agent skills, vendored from the 5.4.4 tag into
  `.claude/skills/` with `.agents/skills/` stubs and the licence notice,
  reviewed against the repo rules.
- `docs/agent-workflow.md` and `/review-pr`:
  - agents act on duplication only when CI flags it in their task;
  - review reports new and newly accepted copies.
- `docs/development.md`: the scheduled levels, the tracking issue, and how
  to dispatch a deep run.

**Part 1 (cloud):** the workflow, configs, skills and docs.

**Part 2 (PC):**
- `python tools/dup.py nightly` and `deep` once on Windows;
- the MCP server and the skills tried in a local Claude Code session;
- dispatch `dup.yml` on the branch and check its artifacts and the issue
  dry run.

**Depends on:** X1a.

**Gate:** `ci:full` (a new workflow). The Part 2 runs. No bench.

---

## X2 onwards — Reductions, planned after X1b

**Scope:** decided after X1b has merged. A deep run is dispatched on
`main`, and X2's planning uses its report to agree the reduction phases
with the user:
- the areas, in priority order (cross-component first, then size,
  production before tests);
- which phases can run in parallel;
- their sizes (about 4000 changed lines each at most), their parts and
  their gates.

X2's plan commit writes one section here per reduction phase and their
rows in status.md, then plans X2 itself. Design §11 holds the rules every
reduction phase follows.

**Depends on:** X1b.

**Gate:** set per phase in its section. Firmware reductions put their
bench checks in Part 2.
