# Code duplication — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

X1a and X1b establish the duplication gate and reports. The reduction
phases use the deep report on `main` (D-16, design §11). X2 records the
shared roadmap in [PR #316](https://github.com/drivelinkorg/drivelink_v2/pull/316).
The X3 section below records the agreed plan for that phase.

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from its section here, in
that phase's own PR. Every phase has a Part 1 (cloud) and a Part 2 (the
user's PC) (D-15, [workflow](workflow.md#parts)).

---

## X1a — The tool and the PR gate

**Plan:** [phase-x1a.md](phase-x1a.md).

**Scope:**
- Settle the X1a facts in design §12 with a run on this repo, and pick
  the minimum size with the user (D-22).
- jscpd 5.4.4: the pin, the `setup_linux.sh dup` profile (pipx), the
  `workspace.py` item and the doctor line (D-19).
- `tools/dup/`: `jscpd.json`, `components.yaml`, `README.md`, and the
  first `baseline.yaml` with today's copies as `existing` (D-18, D-20).
- `tools/dup.py`:
  - the `gate`, `nightly` and `deep` levels;
  - matching against the baseline (known, out of date, new, grown,
    stale);
  - the `update` and `accept` commands;
  - the agent text, `dup-report.json` and the Markdown summary (D-21).
- The `dup` validate check and its own CI job, with the SARIF upload and
  the job summary.
- `docs/development.md`: the gate, the commands and the
  acceptable-duplication policy.
- The PR's Handoff holds the first report per component.

**Part 1 (cloud):** steps 1–9 of the plan, checked on Linux.

**Part 2 (PC):**
- install and run doctor on Windows and in WSL;
- the one-time Windows run of `dup`;
- identical baselines on Windows and Linux;
- a manual proof of the gate's outcomes.

**Depends on:** Plan.

**Gate:** `ci:full` (a new check, a new CI job, setup changes). The
Windows run in Part 2. No bench.

---

## X1b — Scheduled runs, tracking issue, MCP and skills

**Plan:** [phase-x1b.md](phase-x1b.md).

**Scope:**
- Settle the X1b facts in design §12, and tune the near-miss and semantic
  settings with the user (D-29).
- `tools/dup.py`: the tuned `nightly` and `deep` presets, the model
  download (D-28), jscpd's HTML report for those levels, co-change counts
  (D-30), priority scores (D-31), the tracking-issue text (D-27), and the
  `mcp` and `jscpd` subcommands (D-25).
- `.github/workflows/dup.yml` (design §8): nightly and weekly on `main`,
  `workflow_dispatch`, and pull requests changing the duplication tooling
  (D-26); the model cache; artifacts and job summaries; the tracking-issue
  update on `main` and a printed dry run elsewhere.
- The MCP server in `.mcp.json` and in every other agent's project-level
  MCP file (D-25).
- All five jscpd skills, adapted, in `.claude/skills/` with
  `.agents/skills/` stubs and jscpd's licence (D-24).
- `docs/agent-workflow.md` and `/review-pr`: agents act on duplication only
  when CI flags it in their task; review reports new and newly accepted
  copies.
- `docs/development.md`: the scheduled levels, the tracking issue, how to
  dispatch a run, the MCP server and the passthrough.

**Part 1 (cloud):** steps 1–9 of the plan, checked on Linux and by the
`dup.yml` run on the PR.

**Part 2 (PC):**
- `python tools/dup.py nightly` and `deep` once on Windows, the deep one
  downloading the model;
- the MCP server and a skill tried in a local Claude Code session;
- after merge, one dispatch on `main` that creates the tracking issue.

**Depends on:** X1a.

**Gate:** the PR's affected jobs, the `dup.yml` run on the PR, and the
Part 2 runs. No `ci:full`, no bench.

---

## X2 onwards — Reductions, planned after X1b

**Scope:** decided after X1b has merged. A deep run is dispatched on
`main`, and X2's planning uses its report to agree the reduction phases
with the user. It is the first `dup.yml` run on `main`: check that it
creates the tracking issue with the deep section (D-27), and fix what it
doesn't in X2's plan commit. The planning covers:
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

---

## X3 — Firmware components

**Plan** [phase-x3.md](phase-x3.md).

Firmware components outside `core_os/`. Share local PWM+DIR, quadrature
and servo setup, aux channel setup and pure logic that agrees across the
local and aux cascade PID modules. Resolve the other owned groups. X4 owns
the reset-line adapters (D-37).

Part 1 covers reductions, native tests and firmware size comparisons. Part 2
covers the affected bare-board checks and ESP32-S3 sizes if still needed.

X3 depends on X1b and can run alongside X2 and X6. Copies touching
`aux_controller/` wait for aux 9b (#313).
