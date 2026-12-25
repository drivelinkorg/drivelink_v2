---
name: guide
description: Bring the DriveLink user guide and Engineering Handbook (the Pages website under guide/) up to date with main - find what changed since the guide's sync marker and which handbook pages' sources changed, plan the page changes with the user, write them and open the guide PR. Use when the user asks to update, sync or write the guide or user docs, when a roadmap phase is a guide phase, or invokes /guide. Optional argument is a topic to limit the update to, or a phase id when running a guide phase.
---

# Update the user guide

The shared rules are in [docs/agent-workflow.md](../../../docs/agent-workflow.md)
(Hard rules, Guide, Checks, Feedback, Review, PR description), and the writing rules in
[guide/CLAUDE.md](../../../guide/CLAUDE.md). Where the root `CLAUDE.md`
differs, `CLAUDE.md` wins.

Guide work runs only here, never inside an implementation session. The
site holds the Guide and the Engineering Handbook
(`guide/src/content/docs/handbook/`), and this session keeps both current
from one marker (handbook/D-9). It edits `guide/` and nothing else, apart
from a guide phase's own plan files and status row. A product bug or a
missing feature found while writing is reported as feedback, not fixed.

## 1. Orient

1. `git fetch origin`. If the session sits on unrelated uncommitted work,
   stop. Note `origin/main`'s commit: this update describes main up to it.
2. Branch `guide-update-<yyyymmdd>` from `origin/main`, or for a roadmap
   guide phase `<branch_prefix>-phase-<id>` as `/phase` would (see 6).
3. Read [guide/CLAUDE.md](../../../guide/CLAUDE.md), `guide/astro.config.mjs`
   (the sidebar) and the guide section of `docs/development.md`. For
   handbook pages, also read the handbook's own rules file,
   `guide/src/content/docs/handbook/CLAUDE.md`.
4. Run `python tools/guide_sync.py status` (add `--files` for the paths).
   It names the commit the guide describes (`guide/synced.json`), the PRs
   merged since, the changed files by user-facing area and the handbook
   pages to review: each page whose `sources:` paths changed, with the PRs
   that changed them. If it says up to date and no topic was given, tell
   the user and stop.
5. For each user-facing area, read what changed: the commit messages and PR
   descriptions in the range (`python tools/pr.py view <n>`), the diff of the area
   (`git diff <marker>..<head> -- <paths>`), and the current code where the
   diff alone doesn't say what a user sees (CLI help, GUI labels, settings,
   messages). Copy labels and messages from the product, not from the diff's
   intent. For each handbook page to review, read the page, the diff of its
   sources (`git diff <marker>..<head> -- <sources>`) and the code and agent
   docs at the head: handbook facts come from those, never from the Guide or
   from memory. List the open feedback for the pages:
   `python tools/feedback.py list --path <path>`.
6. **Guide phase:** when a roadmap phase is a guide phase, read its roadmap
   section and the PRs it documents too. It follows `/phase`'s plan record
   (`phase-<id>.md`, the status row, `python tools/phases.py sync
   <initiative> --write`, a draft PR) with the steps below as its build.

## 2. Plan with the user (approval point)

1. Map each change to pages: Guide pages to edit, the handbook pages to
   review, pages to add (and where in the sidebar), `<Incomplete>` markers
   to update or remove, screenshots and diagrams that are now wrong, and
   changes with no user impact (say why). Plan the Guide's and the
   handbook's changes together. Read each page before planning its change.
2. Ask about the open choices and the uncertainties in rounds of at most 4
   questions, options first and the recommendation first among them, each
   standing on its own: whether a feature is ready to document or stays
   `<Incomplete>`, where a new topic belongs, which audience a page serves,
   what the product actually does when the code is unclear, and which
   screenshots or photos the user will supply.
3. Post the plan (pages, what changes in each, what is left out and why)
   and write only after the user agrees.

## 3. Write

- Follow guide/CLAUDE.md for every page: plain English, observable steps,
  safety callouts before anything that moves a motor, generated protocol
  components for reference tables, stable paths and headings, sidebar
  entries for new pages, `<Incomplete>` for what is partly done.
- Handbook pages follow the handbook's rules file. Each keeps `kind:` and a
  `sources:` list of the tracked paths it describes (only `handbook/index.mdx`
  may leave it out), and each Mermaid fence has `accTitle:` and `accDescr:`;
  the guide check fails without them (handbook/D-38, handbook/D-40).
- Commit by topic. Never edit generated files (`guide/src/data/generated.json`
  comes from `python tools/guide.py prepare`).
- `python tools/validate.py --only guide` until it passes; preview pages
  that changed shape with `python tools/guide.py serve` and tell the user
  which to look at.
- Move the marker last: `python tools/guide_sync.py mark <origin/main commit from 1.1>`.
  For a topic-limited update, move it only if every user-facing change and
  every handbook page to review in the range is covered or judged to need
  nothing; otherwise leave it and say so in the PR.

## 4. Finish

1. Push and open the PR into `main` with the PR description template: Steps
   are the pages changed; Validation names the guide check and the preview;
   the summary names the range (`<marker>..<commit>`) and the PRs covered,
   and lists the changes judged to need no guide change. File the product bugs
   and other problems you noticed and write the `Feedback:` line
   (docs/agent-workflow.md, Feedback).
2. Ask the user which review to run (docs/agent-workflow.md, Review) and
   fill in the Review section.
3. `python tools/pr.py ready <n>`, then watch CI and fix failures as in
   docs/agent-workflow.md, Checks. Tell the user the PR link and
   the pages to look at. Then stop, apart from fixing CI failures.
