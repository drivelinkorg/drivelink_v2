---
name: Engineering Handbook
prefix: E
branch_prefix: handbook
base: main
roadmap: roadmap.md
state: active
---

# Engineering Handbook — Workflow

Implementation phases run with `/phase handbook [id]`, guide phases with
`/guide` (which then keeps the phase's plan record, status row and PR),
under the rules in [docs/agent-workflow.md](../../docs/agent-workflow.md).
This file holds only what this initiative adds. Each phase branches
`handbook-phase-<id>` from `origin/main` and opens its PR into `main`.

## Read

- [design.md](design.md), all of it, in every phase.
- E1, E2: [docs/development.md](../../docs/development.md) (Validation,
  Checks before a PR, CI) and the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).
- E2: the decision logs in `plans/*/decisions.md` and, from history,
  `plans/multi_controller/decisions.md` at `f0c5c8e3`.
- E3: [tools/genlib/README.md](../../tools/genlib/README.md),
  [hwcaps/README.md](../../hwcaps/README.md),
  [docs/protocol/definitions.md](../../docs/protocol/definitions.md), the
  [component rules](../../firmware/components/CLAUDE.md) on Kconfig versus
  params, and `tools/s3_images.py`.
- E4: `.github/workflows/docs.yml`, the guide jobs of `ci.yml`,
  `tools/guide.py`, `tools/guide_sync.py`, the
  [guide skill](../../.claude/skills/guide/SKILL.md) and
  [guide/CLAUDE.md](../../guide/CLAUDE.md).
- E5, E7a–E9: [guide/CLAUDE.md](../../guide/CLAUDE.md) and, once E5 has
  written it, `guide/src/content/docs/handbook/CLAUDE.md`.
- E6a–E6e: every `CLAUDE.md` and README in the area, and the specs they
  link to.

## Parts

- Implementation and guide phases run in cloud sessions.
- A phase that adds or changes a check (E1, E2, E4) runs it once locally on
  Windows in a local session (D-12); the PR stays a draft until then.
- E7c may take hardware photos in a local session; without them it uses
  `<PhotoSlot>`.

## Extra rules

- **Access** (D-16): implementation phases do not read handbook or Guide
  pages, except E4 and E5 for their tooling and E1 to test the `.rgignore`
  entry. Guide phases read the agent docs and the code as their sources.
- **Two systems** (D-14): no useful technical information leaves an agent
  doc because the handbook has it. The handbook restates in its own words
  and lists its `sources:`.
- **Cleanup preserves meaning** (D-17): every contract, safety rule,
  numeric limit, error code, ordering rule and constraint keeps its
  meaning. Rewording a safety rule is asked first. Each E6 PR lists every
  removed section with its reason and records the area's words before and
  after. History is deleted, not moved (D-18), after checking that the
  hardware log and checklist keep their evidence and criteria.
- **Facts in the handbook** come from the code or the agent docs at the
  marker commit, never from memory or the Guide. A page that finds an
  agent doc wrong stops and reports it; the fix is a `/change` on the
  agent doc.
- No wire change and no safety-rule change is planned; any need for one is
  asked first.
- Nothing published names local paths, bench host names or credentials
  (the site is public).

## Facts to check

- E1: what a root `.rgignore` entry hides from Claude Code's Grep and Glob
  and from Codex's search, recorded in the PR.
- E3: the Kconfig subset in use (types, `range`, `depends on`, `choice`)
  for the parser; how each target registers its types.
- E4: the Mermaid renderer's needs in CI (browser, fonts), its build time,
  and the offline zip serving under `/drivelink_v2/`.
- E5: the sidebar switch's compatibility with Starlight 0.34; Mermaid
  theming in light and dark; Pagefind indexing of the new section.

## Gate

- The `docs` check (E1) gates every later phase that edits agent docs.
- Workflow and validation changes (E1, E2, E4) select every CI job in
  `amd64`; `ci:full` only for a guide toolchain change that may differ on
  `arm64` (E4's plan decides).
- E3 runs the firmware and host checks its type-list change selects, and
  the bare-board conformance checks if the registration code changes
  behaviour (its plan decides with the user).

## Bench

No phase drives hardware. E3 is the only phase that may touch firmware
registration; see Gate.

## Related initiatives

- [Aux controller](../aux_controller/workflow.md),
  [IMU I2C](../imu_i2c/workflow.md),
  [HIL automation](../hil_automation/workflow.md) and
  [Code duplication](../code_duplication/workflow.md) edit READMEs and
  `docs/` files that E2 (citation rewrite) and E6a–E6e (cleanup) also
  edit. An E6 phase starts when its area has no open phase PR or rebases
  on it. After E2, their PRs cite decisions outside `plans/` in the
  qualified form, and the `docs` check enforces it.
- The regular `/guide` sync continues during this initiative; E5 and the
  content phases run as `/guide` sessions and move the one marker
  (D-9).
