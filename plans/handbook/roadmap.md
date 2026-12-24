# Engineering Handbook — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md`, linked from its section here, in that phase's own
PR. A phase is implementation work (`/phase handbook <id>`) or guide work
(run with `/guide`, which keeps the plan record, status row and PR), never
both ([workflow](workflow.md)).

Each section gives a rough size: changed lines of code, tests and docs,
excluding generated outputs and the verbatim restored logs. A phase plan
that finds more than about 4000 splits the phase.

Order: E1 and E3 start in parallel. E2 follows E1, E4 follows E3, and E5
follows both E3 and E4. After E2 the five cleanup phases (E6a–E6e) run in
parallel. After E5 the content phases (E7a–E7h) and E8 run in parallel,
each once the cleanup phase of its area has merged. E9 closes.

---

## E0 — Plan

**Scope:** this folder and the root `CLAUDE.md` row.

**Depends on:** none.

**Gate:** `python tools/validate.py --only gen`.

---

## E1 — Agent-doc checks, index and access rule (implementation)

**Scope:**
- The `docs` check in `tools/validate.py` (design §10): links and anchors
  in tracked Markdown outside `guide/` and `vendor/`; `AGENTS.md` symlinks;
  a README per component directory; `docs/README.md` lists every agent
  doc. Unit tests; `--affected` inputs; the CI job or its place in an
  existing job; `docs/development.md` rows.
- `docs/README.md`, the agent-doc index, with the information hierarchy
  (design §2).
- The `AGENTS.md` symlinks for `aux_controller/` and `fixture/`.
- Fixes for the broken links and anchors the check finds (no other
  rewording; that is E6).
- The access rule (D-16, D-28, D-29) in the root `CLAUDE.md`,
  `docs/agent-workflow.md`, `guide/CLAUDE.md` and the `/phase`, `/change`,
  `/review-pr`, `/bench-run` and `/promote` skills (no `.rgignore` after
  testing VS Code search; D-29).

**Size:** about 1000–1800 lines, depending on the broken links found.

**Depends on:** E0.

**Gate:** the new check runs once locally on Windows (local session,
D-12). Changes under `tools/validation/` select every CI job in `amd64`;
no `ci:full`.

**Plan:** [phase-e1.md](phase-e1.md).

---

## E2 — Decision logs, qualified IDs and the index (implementation)

**Scope:**
- Inventory of the decision IDs cited outside `plans/` and the log each
  belongs to (design §15).
- Restore the finished logs verbatim to `docs/decisions/<initiative>.md`
  (D-13), with a header saying they are frozen.
- Rewrite every bare citation outside `plans/` (597 occurrences in
  Markdown, YAML and code comments at dc859c5) to `<initiative>/D-<n>`.
- The generator: `docs/decisions/README.md` (the index, agent-facing) and
  the `decisions` section of `generated.json`; the `initiatives` section
  from `tools/phases.py` (design §3); both under `gen --check`.
- The bare-ID part of the `docs` check (D-20).
- `docs/agent-workflow.md`: qualified citations outside `plans/`; a
  finished initiative's log moves to `docs/decisions/`.

**Size:** about 1500–2200 lines (the rewrite is mechanical but touches
many files).

**Depends on:** E1.

**Gate:** the changed check runs once on Windows. Code comments change in
firmware and host files, so their build checks run as selected; no
behaviour change, no bench.

**Plan:** [phase-e2.md](phase-e2.md).

---

## E3 — Generated settings and platform references (implementation)

**Scope:**
- The settings generator (design §3): system, loop and module params,
  Kconfig options and S3 image options → `docs/settings.md` and the
  `settings` section of `generated.json`.
- The per-target list of offered module types and its test (D-21) for the
  ESP32-S3, the STM32H723 and vdev.
- The platform generator → `docs/platforms.md` and the `platforms` section.
- Both under `gen --check`, with generator tests; `docs/README.md` lists
  the new files.

**Size:** about 2000–3000 lines.

**Depends on:** E0.

**Gate:** `gen`, `native`, and the firmware and host builds the type-list
and platform data changes select. The plan covers comparison against the
baseline and when to run bare-board conformance.

**Plan:** [phase-e3.md](phase-e3.md).

---

## E4 — Handbook tooling and CI (implementation)

**Scope:**
- `tools/guide_sync.py status`: the "Handbook pages to review" list from
  `sources:` (D-11).
- `tools/guide.py check`: handbook front matter, `sources:` paths, diagram
  titles and descriptions.
- The Mermaid build prerequisites (headless browser) in
  `tools/setup_linux.sh guide`, `docs.yml` and the `ci.yml` guide jobs,
  with the build time measured (design §12).
- `docs.yml` uploads the built site as a PR artifact; the release job
  attaches the offline zip (design §11).
- The `/guide` skill and `docs/agent-workflow.md` (Guide section) cover the
  handbook (D-9). The pointer from `guide/CLAUDE.md` to the handbook's
  rules file moved to E5 (D-41).

**Size:** about 1000–1800 lines.

**Depends on:** E3 (both change `tools/guide.py`).

**Gate:** workflow changes select every CI job in `amd64`; no `ci:full`
(every guide job runs on amd64 only, checked in the plan). The changed
`guide` check runs once on Windows.

**Plan:** [phase-e4.md](phase-e4.md). Part 1 in a cloud session; Part 2
(the Windows guide check and the offline zip served locally) in a local
session.

---

## E5 — Handbook skeleton (guide)

**Scope:**
- The `handbook/` section, its sidebar and the switch between Guide and
  Handbook; Pagefind labels.
- The Mermaid integration with light and dark theming bound to `--dg-*`.
- The front-matter schema (`sources:`, `kind:`) and the sources box.
- Components: `<SettingsTable>`, `<PlatformMatrix>`, `<DecisionIndex>`,
  `<WorkInProgress>`.
- The handbook's rules file `guide/src/content/docs/handbook/CLAUDE.md`
  (design §6) with its `AGENTS.md` symlink, and the link to it from
  `guide/CLAUDE.md` (D-41); one example page per template; the landing
  page, the work-in-progress page.

**Size:** about 1500–2500 lines.

**Depends on:** E3, E4.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e5.md](phase-e5.md).

**Notes from earlier phases:**
- E2: `generated.json` has two sections from `tools/decisions.py`, written
  by `tools/guide.py prepare`. `decisions`: one entry per log
  (`initiative`, `path`, `frozen`, `rows`); each row has `id` (qualified),
  `date`, `area`, `text` (the log's Markdown; relative links are relative
  to `path`, and a frozen log's name files of its deleted `plans/` folder,
  so render those as plain text, as the index does), `status` (`active`, `superseded`, `partly superseded`),
  `superseded_by` (`[{id, partial}]`) and `cited_by` (repository paths).
  `initiatives`: one entry per `plans/<name>/` (`name`, `title`, `state`,
  `base`, `phases`); each phase has `id`, `scope`, `depends`,
  `difficulty`, `importance`, `state` (the status.md cell: `planned`,
  `in progress`, `paused`, `merged`; no GitHub lookup) and `prs` (URLs).
  `<DecisionIndex>` and `<WorkInProgress>` read them. A plans-only change
  doesn't run `docs.yml` or rebuild the site, so both sections lag the
  logs and status tables until the next guide build (which runs prepare)
  or a PR that commits a fresh `generated.json`.
- E4 (plan): Mermaid renders through `rehype-mermaid` (`inline-svg`) with
  the default theme; E5 sets `theme: 'base'` with the placeholder colours
  E4's renderer test uses and replaces them with `var(--dg-*)`, setting
  every variable the test lists as derived, and picks a local font for
  rendering and display (the renderer's `css` option). The guide check
  enforces D-38 and D-40: the kind list in `content.config.ts` must match
  `tools/guide.py`'s, and `handbook/index.mdx` is the only page without
  `sources:`. The release attaches `drivelink-docs-<version>.zip`; the
  how-to-read page or the Guide's Downloads page can mention it. E4's PR
  handoff has the measured build times.
- E4: Mermaid emits `role="graphics-document document"` on its `<svg>`, not
  `role="img"`, so E5's theming step sets `role="img"` (D-38's check wants
  it). `guide/tests/mermaid.test.mjs` holds the placeholders: `BASE_INPUTS`
  (16 base variables), `DERIVED` (variables Mermaid derives on its own that
  these diagram types use: `arrowheadColor`, `sequenceNumberColor`,
  `activationBorderColor`) and `HARDCODED` (colours no theme variable sets:
  `#000` for KaTeX labels, `#e0e0e0` and `red` in the state diagram's CSS,
  and `stroke="black"` on the sequence diagram's async-arrow markers); the
  flowchart's edge-label background is `secondaryColor` at 50% alpha. The
  sequence diagram's default colour attributes are overridden by Mermaid's
  CSS and never painted. Rendering costs about 7 to 13 ms per diagram in CI
  (about 2 s for 150). The D-38 check covers the
  `<svg>` elements a screen reader meets in a page's `<main>`: not
  `aria-hidden` and not inside another `<svg>`. `rehype-mermaid` runs before
  Starlight's Expressive Code, so a `mermaid` fence never becomes a code
  block.

---

## E6a — Agent docs cleanup: firmware (implementation)

**Scope:** design §9 for the firmware components, ESP-IDF platforms, the
S3 target, the firmware `CLAUDE.md` files, `docs/adding-a-module.md` and
`docs/adding-a-target.md`.

**Size:** about 2500–3500 lines.

**Depends on:** E2.

**Gate:** `docs`; no code change.

**Plan:** [phase-e6a.md](phase-e6a.md).

**Notes from earlier phases:**
- From E1 (#337): component directories without a README —
  `firmware/platforms/esp_idf/` itself, its `core/`, `core_os/`, `diag/`
  and `rtos_util/`, and `firmware/targets/esp32s3/`.
  `tools/agent_docs.yaml` lists them as pending for this phase. Write each
  README (or move the entry to `exempt` with a reason) and delete the
  pending entry; the `docs` check reports a pending entry whose README
  exists.

---

## E6b — Agent docs cleanup: STM32, aux controller, fixture (implementation)

**Scope:** design §9 for `firmware/platforms/stm32/`, the H723 target,
`aux_controller/` and `fixture/`.

**Plan:** [phase-e6b.md](phase-e6b.md).

**Size:** about 2500–3500 lines.

**Depends on:** E2.

**Base:** `handbook-e6` (D-51).

**Gate:** `docs`. Starts when aux_controller has no open phase PR touching
these READMEs, or rebases on it.

**Notes from earlier phases:**
- From E1 (#337): component directories without a README —
  `firmware/platforms/stm32/boot/` and `firmware/platforms/stm32/cortex_m7/`.
  `tools/agent_docs.yaml` lists them as pending for this phase. Write each
  README (or move the entry to `exempt` with a reason) and delete the
  pending entry; the `docs` check reports a pending entry whose README
  exists.
- From E6a: `python tools/agent_docs.py compare <base> <paths>` lists the
  numbers, code identifiers, decision IDs and links a rewrite lost (D-48). It
  doesn't see lost prose, so also read the old text against the new. The PR
  explains each loss.
- From E6a: the firmware READMEs link the headings `## Layout` of
  `firmware/platforms/stm32/README.md`; keep that anchor.

---

## E6c — Agent docs cleanup: protocol specs, protocol, hwcaps (implementation)

**Scope:** design §9 for the hand-written specs in `docs/protocol/`,
`protocol/` and `hwcaps/`. Generated blocks are changed only through their
generators. The specs' contracts are kept to the letter where wording
carries the rule.

**Size:** about 3000–4000 lines; the plan splits it if needed.

**Depends on:** E2.

**Base:** `handbook-e6` (D-51).

**Gate:** `docs`, `gen`.

**Plan:** [phase-e6c.md](phase-e6c.md).

**Notes from earlier phases:**
- From E6a: `python tools/agent_docs.py compare <base> <paths>` lists the
  numbers, code identifiers, decision IDs and links a rewrite lost (D-48). It
  doesn't see lost prose, so also read the old text against the new. The PR
  explains each loss.
- From E6a: `docs/protocol/aux-link.md` still cites the aux controller
  `design §6.3`. Headings with phase IDs, such as "Motor controller commands
  (F5a-1)" and "Sources (F4c)" in `core.md`, are linked from the firmware
  READMEs: rename them together with those links.

---

## E6d — Agent docs cleanup: host (implementation)

**Scope:** design §9 for `host/` (READMEs and `CLAUDE.md` files).

**Size:** about 3000–4000 lines; the plan splits it if needed.

**Depends on:** E2.

**Base:** `handbook-e6` (D-51).

**Gate:** `docs`.

**Plan:** [phase-e6d.md](phase-e6d.md).

**Notes from earlier phases:**
- From E1 (#337): `host/test/` has no README (the `bench/` and `hil/`
  READMEs exist below it).
  `tools/agent_docs.yaml` lists it as pending for this phase. Write each
  README (or move the entry to `exempt` with a reason) and delete the
  pending entry; the `docs` check reports a pending entry whose README
  exists.
- From E6a: `python tools/agent_docs.py compare <base> <paths>` lists the
  numbers, code identifiers, decision IDs and links a rewrite lost (D-48). It
  doesn't see lost prose, so also read the old text against the new. The PR
  explains each loss.
- From E6a: the smoke headings of `host/README.md` carry phase IDs ("(F5a-1)",
  "(F6)") and are linked from the firmware READMEs: rename them together with
  those links. The aux list in `host/vdev/README.md` omits
  `controller.aux_cascade_pid`.

---

## E6e — Agent docs cleanup: workflow and development docs (implementation)

**Scope:** design §9 for `docs/bench.md`, `docs/development.md`,
`docs/setup.md`, `docs/pi-setup.md`, `docs/architecture.md`,
`docs/agent-workflow.md`, the root `README.md` and `CLAUDE.md`, tools
READMEs, and the skills (token efficiency only; no workflow change without
the user).

**Size:** about 3000–4000 lines; the plan splits it if needed.

**Depends on:** E2.

**Base:** `handbook-e6` (D-51).

**Gate:** `docs`; skill changes keep `tools/tests/test_agent_files.py`
passing.

**Plan:** [phase-e6e.md](phase-e6e.md).

**Notes from earlier phases:**
- From E1 (#337): `tools/gen/`, `tools/hwcaps/` and `tools/validation/`
  have no README.
  `tools/agent_docs.yaml` lists them as pending for this phase. Write each
  README (or move the entry to `exempt` with a reason) and delete the
  pending entry; the `docs` check reports a pending entry whose README
  exists.
- From E6a: `python tools/agent_docs.py compare <base> <paths>` lists the
  numbers, code identifiers, decision IDs and links a rewrite lost (D-48). It
  doesn't see lost prose, so also read the old text against the new. The PR
  explains each loss.

---

## Running E7a to E8 together

The nine phases run in parallel on `handbook-e7` (D-59). Each branches
`handbook-phase-<id>` from `origin/handbook-e7` and opens its PR into
`handbook-e7`. The orchestrating session answers their questions, reviews and
merges.

**Page paths.** All below `/drivelink_v2/handbook/`. A phase may add pages to
its folder or split one, but keeps these paths, because other sections link
to them.

| Phase | Folder | Pages |
|---|---|---|
| E7a | `overview/` | `at-a-glance`, `architecture`, `command-path`, `repository-map`; it also revises `how-to-read` and the glossary's introduction |
| E7b | `firmware/` | `execution-model`, `modules-and-loops`, `startup`, `shutdown-and-reboot`, `configuration-changes`, `loop-services`, `memory`, `concurrency`, `performance`, `firmware-updates`; it owns the two existing pages |
| E7c | `platforms/` | `esp32s3`, `stm32h723`, `virtual-device`, `hardware-layers`, `pins`, `images-and-memory`, `aux-controller`, `vendor-libraries`; it owns `comparison` |
| E7d | `communication/` | `wire-layers`, `self-description`, `core-operations`, `time-sync`, `aux-link`, `agent-protocol`, `ota-protocol`, `protocol-reference` |
| E7e | `configuration/` | `model`, `validation`, `link-trial`, `platform-availability`, `host-settings`; it owns `settings` |
| E7f | `safety/` | `safety-model`, `state-machines`, `faults-and-recovery`, `safe-mode`, `diagnostics`, `troubleshooting` |
| E7g | `host/` | `libdrivelink`, `cli`, `desktop-app`, `agent-and-leases`, `ros2`, `using-the-virtual-device` |
| E7h | `testing/` | `test-layers`, `hil`, `ci`, `duplication`, `packaging`, `releases`, `development-tools` |
| E8 | `decisions/` | 20–30 decision pages; its plan names them |

**Where two sections meet.** The first one named explains; the other gives a
sentence and links.
- Persistence and generations: E7b (`saved-configuration`); E7e writes no
  page of its own for it.
- How a change is staged and applied: E7b (`configuration-changes`). Which
  values are valid together: E7e (`validation`).
- Arming, the watchdog, faults and stops: E7f. E7b covers only when the loop
  and the start-up run those checks.
- OTA: E7b (`firmware-updates`) for slots, the loader and rollback; E7d
  (`ota-protocol`) for the messages.
- The virtual device: E7c for how it runs the real core; E7g for using it.
- The agent: E7g for sessions and leases; E7d for its protocol.
- The aux controller: E7c for the hardware and firmware; E7d for the link.
- Why something was chosen: E8. Other pages cite the decision's row.

**Shared files.**
- `guide/astro.config.mjs`: each phase adds or edits only its own group, in
  the order of design §5 (labels Overview, Firmware, Platforms,
  Communication, Configuration, Safety and diagnostics, Host software,
  Testing and delivery, Decisions).
- `glossary.mdx`: each phase adds its terms under its own section's heading,
  after checking that no other heading has the term.
- `guide/tests/test_build.py`: each phase raises the page count by its own
  pages.
- The orchestrating session alone edits the landing page
  (`handbook/index.mdx`), `status.md`, `decisions.md`, `docs/decisions/` and
  `guide/src/data/generated.json`. A phase records its decisions in its plan
  and names in its PR any that deserve a row.

**Links to another phase's page** fail the guide check until that page is on
the branch. Write the sentence without the link and list it in the PR's
handoff (page, words to link, target path); the links go in once all the
pages are merged.

**An agent doc that disagrees with the code:** the page says what the code
does, and the PR lists the mismatch (file, line, what the code does). The
doc's fix is a separate `/change`. If a safety rule or a limit is involved,
the phase stops on that point and asks.

---

## E7a — Handbook: overview (guide)

**Scope:** the Start and Overview sections (design §5): system context,
architecture and component map, a command end to end, repository map,
glossary.

**Size:** about 1500–2500 lines.

**Depends on:** E5.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7a.md](phase-e7a.md)

**Notes from earlier phases:**
- E5, for every content phase (E7a–E8): the writing rules, page templates
  and component list are in
  [the handbook's CLAUDE.md](../../guide/src/content/docs/handbook/CLAUDE.md),
  with one example page per kind. Register each page in the Handbook groups
  of `guide/astro.config.mjs` and raise the page count in
  `guide/tests/test_build.py`. The landing page is the orchestrating
  session's ([Running E7a to E8 together](#running-e7a-to-e8-together)).
- E5: Mermaid lays a flowchart out without regard to subgraph titles: an
  edge label can cover one. Check every diagram in the built page, in both
  themes. A sequence `Note` doesn't widen for its text; span it over more
  participants.
- E5: the glossary is a starter with the terms of the example pages. Add
  the terms each page uses.

---

## E7b — Handbook: firmware (guide)

**Scope:** the Firmware section (design §5).

**Size:** about 2500–3500 lines.

**Depends on:** E5, E6a.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7b.md](phase-e7b.md).

---

## E7c — Handbook: platforms (guide)

**Scope:** the Platforms section (design §5), with hand-drawn pinout
figures from `hwcaps` data; photos are optional (`<PhotoSlot>`, a local
session, D-12).

**Size:** about 2500–3500 lines.

**Depends on:** E5, E6a, E6b.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7c.md](phase-e7c.md).

---

## E7d — Handbook: communication (guide)

**Scope:** the Communication section (design §5).

**Size:** about 2000–3000 lines.

**Depends on:** E5, E6c.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7d.md](phase-e7d.md)

---

## E7e — Handbook: configuration (guide)

**Scope:** the Configuration section (design §5), including the host
settings inventory.

**Size:** about 2000–3000 lines.

**Depends on:** E5, E6a, E6c.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7e.md](phase-e7e.md).

---

## E7f — Handbook: safety and diagnostics (guide)

**Scope:** the Safety and diagnostics section (design §5).

**Size:** about 2000–3000 lines.

**Depends on:** E5, E6a, E6c.

**Gate:** the `guide` check; run with `/guide`. Safety statements are
checked against the agent docs and the code, never inferred.

**Plan:** [phase-e7f.md](phase-e7f.md).

---

## E7g — Handbook: host software (guide)

**Scope:** the Host software section (design §5).

**Size:** about 2000–3000 lines.

**Depends on:** E5, E6d.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7g.md](phase-e7g.md).

---

## E7h — Handbook: testing and delivery (guide)

**Scope:** the Testing and delivery section (design §5).

**Size:** about 2000–3000 lines.

**Depends on:** E5, E6e.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e7h.md](phase-e7h.md).

---

## E8 — Handbook: decisions (guide)

**Scope:** 20–30 decision pages (design §7; the index page came with E5),
the list agreed in the plan.

**Size:** about 2500–3500 lines.

**Depends on:** E2, E5.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e8.md](phase-e8.md).

**Notes from earlier phases:**
- E2: the agent-facing index is `docs/decisions/README.md` (generated by
  `tools/decisions.py`): every row of the five logs with its status and the
  files that cite it. The decision index page renders the site's
  `decisions` section (E5 note) the same way, by initiative, with the
  status and cited-by columns and links from each decision page to its
  rows. Statuses come from the rows' own words: "superseded by D-<n>" is
  whole only when the sentence starts with it; a named part ("*Timer
  superseded by ...*") or "in part" makes it partial (multi_controller has
  ten partial rows, none whole). Decision pages cite rows by qualified ID.
- E5: the decision index page exists (`handbook/decisions/`). A row's anchor
  is its ID with `/` as `-`: `/drivelink_v2/handbook/decisions/#imu_i2c-D-3`.
  `decisions/two-documentation-systems.mdx` is the example page. What is
  left is the 20–30 decision pages.

---

## E9 — Completion audit (guide)

**Scope:** the Guide's update for what merged since the marker (D-64); the
handbook pages that later PRs made wrong; the coverage audit against design
§5; cross-links between the Guide's concept pages and the handbook;
accessibility review; the offline zip served and checked; the marker moved;
the completion criteria (design §13) recorded in the PR.

**Size:** about 1300–2200 lines.

**Depends on:** E1–E8.

**Gate:** the `guide` check; run with `/guide`.

**Plan:** [phase-e9.md](phase-e9.md).

**Notes from earlier phases:**
- E2: the bare-ID rule does not scan the guide's human content (D-28,
  D-34). One bare decision ID sits in `guide/src/components/diagrams/`
  (found by count, not read); qualify it, and any other in the guide's
  pages, against the index `docs/decisions/README.md`.
- E6: phase history and plan citations remain outside the agent docs. About
  40 code files cite "design §n" of an initiative folder in comments; they
  state the rule or cite a decision before that folder is deleted, starting
  with `plans/aux_controller/`. Three `protocol/defs/` files name old phases
  in descriptions (`registry.yaml` `core_command`, `diag_codes.yaml`
  `ManagerStartFailed`, `imu.i2c.yaml` `available`). Item descriptions are
  part of the descriptor hash, so change them with the next definitions
  change, not on their own.
