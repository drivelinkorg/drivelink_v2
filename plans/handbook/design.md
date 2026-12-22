# Engineering Handbook — Design

[Roadmap](roadmap.md) · [Status](status.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

DriveLink gets two documentation systems with separate readers (D-14):

1. **Agent docs**: everything outside `guide/` (`CLAUDE.md`/`AGENTS.md`,
   READMEs, `docs/`, skills, `plans/`). They stay the authoritative,
   concise, current reference for AI coding agents and are cleaned up,
   indexed and checked by this initiative (D-17, D-19, D-20).
2. **The Engineering Handbook**: a new section of the existing Starlight
   site at `/drivelink_v2/handbook/` (D-2) that explains DriveLink's
   architecture, configuration, implementation, decisions and behaviour to
   people in plain language with diagrams (D-1, D-7).

Both draw on shared generated data where the repository has an
authoritative definition (D-4, D-8, D-21).

Out of scope: a libdrivelink C++ API reference (D-10); an online
per-version archive (D-6); rewriting the Guide's existing pages (the
regular `/guide` sync keeps them; E9 adds cross-links only); `plans/`
content apart from the restored decision logs (D-13);
`plans/hardware-checklist.md` and `plans/hardware-log.md`; any wire or
safety-rule change.

---

## 1. Where we start (main at dc859c5, verified)

### 1.1 Agent docs

| Set | Size | Notes |
|---|---|---|
| `CLAUDE.md` (15 files) | 6.6k words | 13 have an `AGENTS.md` symlink (`tools/doctor.py` checks the symlinks); `aux_controller/CLAUDE.md` and `fixture/CLAUDE.md` have none, so Codex and Antigravity miss those rules. |
| READMEs (66 outside `vendor/`) | 61k words | Dense contracts and source maps, e.g. `firmware/components/core/README.md` (boot, staging, persistence, link trial, capture in 138 lines). |
| `docs/` hand-written | 61k words | `docs/protocol/*.md` 31k (specs), `docs/development.md` 12.8k, `docs/bench.md` 11.1k, `docs/setup.md` 1.4k, `docs/architecture.md` 23 lines. |
| `docs/` generated | 15k words | `docs/protocol/types/*.md`, `docs/protocol/registry.md` and `diag-codes.md` blocks (`tools/gen/gen.py`); `docs/boards/` (`tools/hwcaps`). |
| Skills (`.claude/skills/`) | 18k words | Workflow instructions with `.agents/skills/` stubs (`tools/tests/test_agent_files.py`). |
| `plans/` | 112k words | Initiative folders, hardware checklist and log. |

History markers (phase IDs and bare decision IDs) sit in current agent
docs: 70 in `docs/bench.md`, 36 in `firmware/targets/stm32h723/README.md`,
34 in `docs/protocol/core.md`, 16 in `docs/development.md`. `docs/bench.md`
mixes current procedure with one-off qualification sections (M7a–M14).
Nothing checks Markdown links outside `guide/`: the `gen` check
(`tools/validation/plans.py` `plan_gen`) runs generators, notices and
version checks only.

### 1.2 The Guide

- Astro 5.6 and Starlight 0.34 (`guide/package.json`), base
  `/drivelink_v2/`, trailing slashes, Pagefind search, edit links
  (`guide/astro.config.mjs`).
- 55 `.mdx` pages, about 3.8k lines, in 7 sidebar groups: Get DriveLink,
  Concepts, PC Bench, Pi Robot, ROS 2 Robot, Reference, Support.
- 12 hand-drawn SVG diagram components in `guide/src/components/diagrams/`
  bound to `var(--dg-*)` tokens; a figure lightbox; `<Incomplete>`,
  `<GuiScreenshot>`, `<PhotoSlot>`, `<ProtocolModules>`, `<ProtocolCodes>`.
- `tools/guide.py prepare` writes `guide/src/data/generated.json`
  (version, release assets, firmware, screenshots, and `protocol`:
  descriptor hash, message types, channel ranges, results, details,
  diagnostics, types with params).
- Written only by `/guide`, in its own session, from the marker
  `guide/synced.json` (`tools/guide_sync.py status`). The marker is at
  `f4a0fa8` (2026-12-18), 18 merged PRs behind `main`; e.g. the Guide still
  names `imu.bno055`, which `imu_i2c` I2 renamed to `imu.i2c`
  (`protocol/defs/imu.i2c.yaml`). This lag is by design.
- `.github/workflows/docs.yml` builds and checks the site on PRs that touch
  its inputs (no artifact, no preview deploy) and deploys `main` to Pages
  with the signed apt repository preserved. `ci.yml` builds a
  `guide-preview` artifact when selected, and at `v*` tags assembles the
  release build and deploys it (`apt-publish`, `guide-deploy`).
- The repository and the Pages site are public.

### 1.3 Generators

- `tools/gen/gen.py`: `protocol/defs/*.yaml` → C++ headers, the protocol
  docs above and `host/data/planning.json`; `--check` in the `gen` check.
- `tools/hwcaps/`: `hwcaps/defs/` (registry, MCUs, boards) → board sources,
  headers and `docs/boards/`.
- `tools/genlib/`: the driver both share.

### 1.4 Configuration sources

- Device settings: `protocol/defs/system.yaml` (type 0x00: status rate,
  watchdog, `limits.*`, `diag.*`, `link.*`), `loop.yaml`, and one YAML per
  module type, each item with type, unit, range, default and flags
  (`persist`, `reboot_required`, `locked_while_armed`).
- Build settings: 34 Kconfig options in 7 files (`firmware/components/core`,
  `diag`, `platforms/esp_idf/uart_comm`, `motor_hal`, `rotary_encoder_hal`,
  `targets/esp32s3/main`, `aux_controller/targets/esp32s3/main`), with
  ranges and help text.
- Image options: the S3 `sdkconfig` fragments and `tools/s3_images.py`.
- Boards: `hwcaps/defs/boards/*.yaml` and `mcus/*.yaml`.
- Module types per target: registered in C++ (`firmware/targets/esp32s3/main/main.cpp`,
  the STM32 module adapters, vdev), not declared in data (D-21).
- Host settings (agent config, GUI, CLI options, ROS launch parameters) are
  not yet inventoried; E7e's plan does that.

### 1.5 Decision records

- Live READMEs, YAML comments and code cite bare IDs (597 occurrences of
  `D-<n>` in tracked text outside `plans/` and `vendor/`, 66 distinct in
  Markdown), most from the multi-controller log (178 rows), which commit
  `2ad3a407` deleted from the tree on 2026-12-17; it exists at `f0c5c8e3`.
- Every initiative numbers from D-1 (aux_controller 17 rows, imu_i2c 30,
  code_duplication 44), so a bare ID is ambiguous. aux_controller's older
  decisions are in its `design.md` §2; esp32s3_images and
  workspace_portability kept theirs in their deleted `design.md`.
- `docs/architecture.md` links an older archive at `5027f7a`
  (`plans/archive/`, 40 files).

### 1.6 Gaps the handbook fills

No narrative of the firmware's execution model (tasks, cores, priorities,
stacks, tick); no single settings reference across device settings,
Kconfig, images and host settings; no platform comparison (S3, H723, F411,
vdev); startup, shutdown, arming and the link trial only as prose; no
readable record of the decisions; no current-versus-in-progress view.

---

## 2. Two documentation systems (D-14, D-16)

| | Agent docs | Engineering Handbook |
|---|---|---|
| Where | Everything outside `guide/` | `guide/src/content/docs/handbook/` |
| Readers | AI coding agents (and contributors who want the contracts) | People (D-1) |
| Style | Self-contained, precise, concise, current facts only | Plain language, explanations, diagrams, tables |
| Updated | In the implementation PR, with the code | By `/guide` from the marker (D-9); generated data in the PR (D-4) |
| Authority | Authoritative with the code | Derived; each page names its `sources:` (D-11) |
| History | None; git keeps it (D-18) | Decision pages and the index (D-5) |

- **Duplication is accepted** where the readers need different text. The
  handbook restates in its own words and cites its sources; agent docs
  never shrink because the handbook explains the same thing.
- **Conflicts**: the code wins, then the agent docs. A handbook page that
  disagrees with them is fixed in the next `/guide` run (or a `/guide` run
  started for it). An agent doc that disagrees with the code is a bug,
  fixed with `/change` or in the phase that finds it.
- **Agents stay out of the guide's human content** (D-16, D-28, D-29). The
  root `CLAUDE.md`, the `/phase`, `/change`, `/review-pr`, `/bench-run` and
  `/promote` skills and `docs/agent-workflow.md` say: do not read
  `guide/src/content/`, `guide/src/components/diagrams/` or
  `guide/screenshots.json` during development, implementation, debugging
  or review; read them only to create, maintain or validate the guide, or
  when the user asks for human-facing documentation work. Guide code, tests
  and generated data stay readable for build fixes. No root `.rgignore` or
  `.ignore` file is committed (D-29): VS Code desktop Search and Quick Open
  run ripgrep without `--no-ignore-dot`, so either file hides
  `guide/src/content/` from VS Code's default search.
- **Information hierarchy of the agent docs** (E1 writes it down, E6
  applies it):
  1. Root `CLAUDE.md`: repository rules and the "Read for the task" table.
  2. Area `CLAUDE.md`: the area's rules.
  3. `docs/`: cross-area specifications (protocol, development, bench) and
     generated references.
  4. Component READMEs: the component's contracts, source map and
     constraints.
  5. `plans/`: initiative state, read when a task belongs to one.

  `docs/README.md` (new, E1) is the index: one line per agent doc, so an
  agent can find the right file without a search.

---

## 3. Shared data and generation (D-4, D-8, D-20, D-21)

One generator per source writes both an agent-facing Markdown output and a
`generated.json` section for the site. Every output is checked with
`--check` under the `gen` check, so a PR that changes a source and not its
outputs fails.

| Source | Agent output | Site output | Phase |
|---|---|---|---|
| `protocol/defs/` (exists) | `docs/protocol/types/`, registry and diag blocks | `protocol` | — |
| `hwcaps/defs/` (exists) | `docs/boards/` | — | — |
| System, loop and module params; Kconfig; S3 image fragments | `docs/settings.md` | `settings` | E3 |
| Boards, MCUs, peripheral pools, link transports, images, limits, offered types per target (D-21) | `docs/platforms.md` | `platforms` | E3 |
| Decision logs (`plans/*/decisions.md`, `docs/decisions/*.md`), via `tools/decisions.py` (D-36) | `docs/decisions/README.md` index | `decisions` | E2 |
| Initiative status (`plans/*/status.md`, via `tools/phases.py`) | — | `initiatives` | E2 |

- **Generated vs hand-written.** Generated: anything a definition file
  states (names, IDs, types, units, ranges, defaults, flags, help text,
  per-board availability, pin tables, codes, decision rows, phase
  states). Hand-written: what things mean, why, how they interact, how to
  choose values, and failure behaviour. A generated table is never
  edited by hand; a page around it explains it.
- **Settings reference** (`docs/settings.md`, `settings`): every setting
  with its layer (build: Kconfig and image; boot: `reboot_required`;
  runtime: live), type, unit, range, default, flags, where it is stored,
  which targets have it, and a link to its definition. Kconfig is parsed
  from first-party `Kconfig` files with a small declaration parser (D-30).
- **Platform matrix** (`docs/platforms.md`, `platforms`): per target and
  vdev: MCU, cores, clock, memory, external flash, peripheral pools, link
  transports, images, offered module types, and the limits that differ.
  The offered types come from a per-target list with a test that compares
  it with the registered factories (D-21, D-31). Platform facts used by
  firmware come from shared target data (D-32).
- **Decision index**: one row per decision of every log, qualified ID,
  date, area, text, status (active, superseded by …), and the files that
  cite it (D-35: files, not lines; a PR that adds or removes a citation
  regenerates the index).
- **Work in progress**: active initiatives with their phase table, so the
  handbook can show what is current, in progress and planned without
  repeating plans.

---

## 4. The handbook site (D-2, D-6, D-7, D-9, D-11)

- **Place**: `guide/src/content/docs/handbook/`, served at
  `/drivelink_v2/handbook/`. The Guide and the Handbook each get their own
  sidebar with a switch between them (the site's own route middleware and
  `Sidebar` override, D-43). One Pagefind index searches both, with
  results labelled by section.
- **Writing rules**: `guide/src/content/docs/handbook/CLAUDE.md` holds the
  handbook's rules (§6); `guide/CLAUDE.md` keeps the Guide's and points
  there. The site build skips the file (D-45).
- **Front matter**: Starlight's schema is extended (in
  `guide/src/content.config.ts`) with `sources:` (repository paths, D-11)
  and `kind:` (overview, explanation, subsystem, reference, decision).
  Every page has both; only the section landing page may omit `sources:`
  (D-40). A
  page renders its sources as a "Sources" box of links to GitHub: `main`
  in a development build, the `v<version>` tag in a release build (D-42).
- **Diagrams** (D-7, D-37): Mermaid fences rendered to inline SVG at build
  time by `rehype-mermaid` (`inline-svg`, Playwright's Chromium), with the
  theme bound to the `--dg-*` tokens for light and dark by rendering with
  placeholder colours and replacing them with `var(--dg-*)`, a title and a
  text description for each (`accTitle`, `accDescr`). Hand-drawn SVG
  components for the architecture overview, pinouts and board figures. E4
  adds the renderer and the browser to `setup_linux.sh guide`,
  `dev.py guide setup`, `docs.yml` and the `ci.yml` guide jobs and measures
  the build time; E5 adds the theming and the font (Inter, shipped
  for these diagrams only, D-44).
- **Generated components**: `<SettingsTable>` (filter by layer, target,
  module type), `<PlatformMatrix>`, `<DecisionIndex>`, `<WorkInProgress>`,
  plus the existing protocol components. Filtering uses small local
  scripts (no external scripts, guide rule).
- **Status of content**: a feature only partly on `main` gets
  `<Incomplete>` as in the Guide. Pages describe `main` at the marker;
  plans appear only through the generated work-in-progress page.
- **Cross-links**: the Guide's concept pages link to the handbook page that
  explains the internals; handbook pages link to the Guide for tasks (E9).
- **Accessibility**: Starlight's baseline (landmarks, skip link, keyboard
  navigation, contrast tokens); every diagram and figure has a text
  alternative; tables have header rows; colour is never the only signal.
  The guide check audits diagram titles and alt text.
- **Public**: everything published is public, so the handbook names no
  local machine paths, bench host names or credentials.

---

## 5. Information architecture and coverage (D-15)

Sections of the handbook sidebar, the pages each holds, and the phase that
writes them. Each phase plan agrees its final page list.

| Section | Pages | Phase |
|---|---|---|
| Start | How to read the handbook (audience, Guide vs Handbook, page kinds, sources box), glossary (handbook terms; links to the Guide's glossary) | E5, E7a |
| Overview | DriveLink at a glance (system context), architecture and component map, how a command travels end to end, repository map | E7a |
| Firmware | Execution model (tasks, cores, priorities, stacks, the tick), modules, instances and loops, startup and boot stages, shutdown and reboot, configuration transactions and persistence, loop services (groups, sources, capture, test generation), memory and resources, timing and concurrency, performance and limits, firmware updates (OTA, loader, rollback) | E7b |
| Platforms | Platform comparison (generated matrix), ESP32-S3, STM32H723, virtual device, hardware layers (`core_os`, seams, HALs), pins and `hwcaps`, images and memory maps, aux controller (S3 and F411 aux), vendor libraries and licences | E7c |
| Communication | Layers of the wire (framing, registry, channels), self-description and the descriptor hash, core operations, time sync, the aux link, the agent protocol, the OTA protocol, protocol and code reference (generated) | E7d |
| Configuration | The configuration model (build, boot, runtime), settings reference (generated), how settings interact and are validated, persistence and generations, the link trial, platform availability, host configuration (agent, GUI, CLI, ROS) | E7e |
| Safety and diagnostics | The safety model (arming, watchdog, faults, emergency stop, link loss), state machines, fault handling and recovery, safe mode and crash records, diagnostics and codes, troubleshooting by symptom (engineering view) | E7f |
| Host software | libdrivelink concepts (sessions, services, snapshots), CLI, desktop app, agent and leases, ROS 2 integration, virtual device | E7g |
| Testing and delivery | Test layers (native, vdev, HIL, bench), HIL architecture and the RP2350 fixture, CI and `validate.py --affected`, the duplication gate, packaging, versioning and releases, development tooling | E7h |
| Decisions | Decision index (generated), 20–30 decision pages | E8 |
| Work in progress | Active initiatives and phases (generated) | E5 |

Coverage of the areas the user listed (the E9 audit checks each row):

| Area | Section |
|---|---|
| System architecture | Overview |
| Firmware architecture and execution model | Firmware |
| Host software and libraries | Host software |
| Hardware platforms and differences; HAL and backends | Platforms |
| Communication interfaces and wire protocols | Communication |
| Subsystems and their implementations | Firmware, Platforms, Communication, Host (each subsystem page uses the subsystem template) |
| Configuration and parameter management | Configuration |
| Initialization and shutdown | Firmware |
| Runtime behaviour and state machines | Firmware, Safety |
| Timing, scheduling, concurrency, resources | Firmware |
| Safety, fault handling, recovery | Safety and diagnostics |
| Diagnostics and troubleshooting | Safety and diagnostics |
| Testing, HIL, CI/CD | Testing and delivery |
| Performance, memory, hardware limits | Firmware, Platforms |
| External dependencies and vendor libraries | Platforms |
| Decisions, rationale, alternatives, superseded approaches | Decisions |
| Current, ongoing and future work | Work in progress, `<Incomplete>` |
| Added by the repository: aux controller, fixture, OTA, agent and ROS, packaging | Platforms, Testing, Firmware, Host |

---

## 6. Page templates and writing style

**Templates** (E5 writes one example page of each and the rules file):

- *Overview*: what it is in three sentences; a diagram; the parts and how
  they relate; where to go next.
- *Subsystem*: summary (what and why); where it fits (diagram); how it
  works (concepts, flows, state machine); configuration (a generated table
  excerpt); limits and failure behaviour; platform differences; decisions
  (links to decision pages); sources box; related pages.
- *Explanation*: one question per page ("How a SAVE survives power loss"),
  answered with a sequence diagram and prose.
- *Reference*: a generated table with a short "how to read this".
- *Decision*: status (accepted, superseded by …), date, the decision rows
  it summarises (qualified IDs), context, decision, alternatives
  considered, consequences, related pages.

**Style**:
- Plain English, short sentences, present tense, describing `main`.
- Explain each term on first use or link the glossary.
- Units with every number; ranges and defaults come from generated data.
- Code identifiers in backticks as names the reader will meet; no code is
  needed to follow a page.
- No phase IDs or dates in prose; decisions are cited by qualified ID.
- A page is about one subject and stays readable in one sitting (split
  above about 1500 words).
- The Guide's safety callouts apply where a page describes motion.

---

## 7. Decision records (D-5, D-13, D-20)

- **Qualified IDs**: outside `plans/`, a decision is cited as
  `<initiative>/D-<n>` (`multi_controller/D-169`, `imu_i2c/D-3`). Inside
  an initiative's own folder the bare form stays.
- **Frozen logs**: finished initiatives' logs are restored verbatim to
  `docs/decisions/<initiative>.md` (multi_controller's `decisions.md` from
  `f0c5c8e3`; others whose decisions agent docs cite, from their design
  files, as E2's inventory finds). They are never edited. A live
  initiative's log moves there when the initiative finishes (E2 adds this
  step to the agent workflow).
- **Index**: generated from both locations (§3), with the citing files, so
  a reader can go from a README to the decision and back.
- **Check** (D-20): a bare `D-<n>` outside `plans/` fails; a qualified ID
  must resolve to an index row.
- **Decision pages** (E8): 20–30 hand-written pages for the decisions that
  shaped the architecture (candidates: self-describing device and generic
  host; YAML definitions and the generator; loops and the staging slot;
  hwcaps and the layout checker; persistence generations; the link trial;
  the agent and leases; no wire backward compatibility; the aux
  controller; the H723 port and USB link; the S3 images; vdev on the real
  core; the HIL fixture; one version for the repo; the two documentation
  systems). E8's plan picks the list with the user. Superseded approaches
  appear in a page's alternatives and in the index's status column.

---

## 8. Keeping it accurate (D-4, D-9, D-11)

| Content | Updated by | When | Guard |
|---|---|---|---|
| Agent docs | The implementation PR | With the code | Review (`/review-pr` checks it), the `docs` check (links, index, symlinks, bare IDs) |
| Generated outputs (agent and site) | The implementation PR | With the source | `gen --check` |
| Handbook pages | `/guide` | On demand, batched | `tools/guide_sync.py status` lists pages whose `sources:` changed; the guide check fails on a dead source path, a dead link or stale generated data |
| Decision pages | `/guide` | When a decision row they summarise is superseded | The index marks the row; `guide_sync` lists the page |

- `tools/guide_sync.py status` gains a "Handbook pages to review" list:
  every page whose `sources:` paths changed since the marker, with the
  PRs that changed them. `/guide` reviews those pages, plans changes with
  the user and moves the one marker.
- Developers and agents: an implementation PR updates its agent docs and
  regenerates; it does not touch handbook prose (D-9) apart from the
  smallest fix that keeps the guide building (a renamed source path).
- Review: `/review-pr` checks agent docs against the change; `/guide`
  PRs get the same review options as today.

---

## 9. Agent docs cleanup (D-14, D-17, D-18)

**Principles**
- Current facts only: no "added in H2g", no one-off qualification
  procedures of finished phases, no phase IDs as narrative. Decisions are
  cited by qualified ID.
- One rule in one place: rules in the nearest `CLAUDE.md`; contracts and
  the source map in the component README; cross-area specs in `docs/`.
  Elsewhere, a link.
- Preserve meaning: every contract, safety rule, numeric limit, error code,
  ordering rule and constraint survives with the same meaning. A wording
  change to a safety rule is asked first (root `CLAUDE.md`). Each PR lists
  every removed section with the reason.
- Nothing leaves because the handbook has it (D-14).
- Measure words per file before and after; the numbers go in the PR.

**README template** (light, sections in this order when they apply):
purpose (one or two sentences); contracts; source map; constraints
(real-time, memory, platform); tests; links.

**Per area** (E6a–E6e; each plan lists its files and agrees the changes):
- E6a firmware components, ESP-IDF platforms, the S3 target, firmware
  `CLAUDE.md` files, `docs/adding-a-module.md`, `docs/adding-a-target.md`
  (~24k words);
- E6b STM32 platforms, the H723 target, `aux_controller/`, `fixture/`
  (~22k);
- E6c the specs in `docs/protocol/`, `protocol/`, `hwcaps/` (~33k);
- E6d `host/` (~34k);
- E6e workflow and development docs: `docs/bench.md`,
  `docs/development.md`, `docs/setup.md`, `docs/pi-setup.md`,
  `docs/architecture.md`, `docs/agent-workflow.md`, the root README and
  `CLAUDE.md`, tools READMEs, and the skills for token efficiency only (no
  workflow change without the user) (~47k).

`docs/bench.md` keeps the current bench, ports, rules and the procedures a
current test, check or checklist entry uses; one-off sections of finished
phases are deleted (D-18) after checking that `plans/hardware-log.md` and
`plans/hardware-checklist.md` keep their evidence and pass criteria.

---

## 10. Checks (D-11, D-19, D-20)

- **`docs` check** (new in `tools/validate.py`, Python only, seconds):
  - links and `#anchors` in tracked Markdown outside `guide/` and
    `vendor/` resolve (GitHub anchor rules);
  - `blob/main` and `tree/main` links to this repository name existing
    paths (D-27); frozen records are skipped (D-23);
  - every `CLAUDE.md` has an `AGENTS.md` symlink, read from the git index;
  - every component directory has a README, is exempt with a reason, or is
    pending with the E6 phase that writes it (D-25; data in
    `tools/agent_docs.yaml`);
  - `docs/README.md` lists every agent doc;
  - (E2) no bare decision ID outside `plans/`, and qualified IDs resolve;
    the decision index is current. This part scans every tracked text
    file, code and YAML comments included, outside `plans/`, vendored
    libraries, the guide's human content and the logs; for code-only
    changes it runs through `test_agent_docs.RepoTest` in `gen` (D-34).
  Its inputs are all tracked Markdown outside `guide/` and vendored
  libraries, `plans/` and the skills included (the check's
  `reads_agent_files` flag), plus the decision sources, so `--affected`
  selects it for any doc change: a plans-only push runs the light `docs`
  CI job (D-22). Component code trees are not inputs; a new component
  without a README fails the check's repository test in `gen`. It runs in
  CI on Linux, and once locally on Windows (D-12).
- **`gen`**: the new generated outputs (§3) join `--check`.
- **`guide`**: handbook front matter is valid and `sources:` paths are
  tracked (D-40); links resolve (existing audit); Mermaid renders without
  errors; every `<svg>` on a handbook page has `role="img"`, a title and a
  description, checked in the built HTML (D-38); Pagefind indexes the
  handbook.

---

## 11. Versions, preview, publishing and offline use (D-6)

- One live site: `main` with the development banner, the release build at
  `v*` tags (as today).
- **PR preview**: `docs.yml` uploads the built site as the `guide-site`
  PR artifact, kept 14 days (no deploy), so a reviewer can download and
  serve it with `python tools/guide.py serve` (D-39).
- **Offline**: at a `v*` tag `apt-publish` packs the release guide it
  builds into `drivelink-docs-<version>.zip` (Guide and Handbook), uploads
  it to the GitHub release and adds it to `SHA256SUMS` (D-39). The zip
  holds `drivelink-docs-<version>/drivelink_v2/`, a root page redirecting
  there and a README; `python -m http.server` in that folder serves it
  under `/drivelink_v2/`. `python tools/guide.py zip` builds it. Pages of
  older versions come from older zips.
- **Access**: public, like the repository (§4).

---

## 12. Repository integration and costs

| Change | Where |
|---|---|
| Handbook pages, rules, components | `guide/src/content/docs/handbook/`, `guide/src/components/` |
| Generated site data | `guide/src/data/generated.json` (new sections) |
| Generated agent references | `docs/settings.md`, `docs/platforms.md`, `docs/decisions/` |
| Generators | `tools/decisions.py` (E2, D-36); `tools/handbook/reference.py` (E3, D-33) |
| Checks | `tools/validation/` (`docs`), `tools/guide.py check`, `tools/guide_sync.py` |
| CI | `docs.yml` (browser, artifact), `ci.yml` guide jobs (browser), release job (zip) |
| Agent instructions | root `CLAUDE.md` (rule, table row), workflow skills, `docs/agent-workflow.md`, `guide/CLAUDE.md` |

- **Dependencies**: a Mermaid build-time renderer and a headless Chromium
  in the guide build (E4/E5 pick and pin); possibly a Kconfig parser (E3).
  No new runtime dependency for the device or the host.
- **CI time**: the `docs` check adds seconds; the guide build grows by
  the Mermaid rendering (E4 measures; budget about 3 minutes, a larger cost
  goes back to the user).
- **Repository size**: roughly 60–80 handbook pages (about 10k lines of
  `.mdx`), the restored logs (multi_controller: 277 lines), generated
  Markdown of a few thousand lines.
- **Effort**: about 35–40k changed lines over 21 phases (roadmap sizes).
  Ongoing: each `/guide` run also reviews the handbook pages
  `guide_sync` lists; each implementation PR keeps its agent docs current,
  as today.

---

## 13. Completion criteria

The initiative is complete when:
1. Every row of the coverage table (§5) has its pages on `main`, written to
   the templates, each with valid `sources:`.
2. The generated settings, platform, protocol and decision references and
   the work-in-progress page render from generated data with `--check` in
   CI.
3. The `docs` check passes on `main` with all its parts, bare IDs
   included.
4. Every agent-doc area (E6a–E6e) is cleaned, with before/after word
   counts recorded in its PR and no contract lost (review).
5. The access rule in `CLAUDE.md`, `docs/agent-workflow.md` and the
   workflow skills keeps agents out of the guide's human content (E1,
   D-29).
6. `/guide` covers the handbook, and `guide_sync` lists stale handbook
   pages.
7. A release (or a dry run of the release job) attaches the offline zip,
   and it serves locally.
8. The E9 audit passes: coverage, cross-links, accessibility checks.

---

## 14. Risks and limits

- **Handbook lag**: prose trails `main` between `/guide` runs by design;
  the sources list and the banner make it visible. Generated tables do not
  lag.
- **Losing a contract in the cleanup**: mitigated by the preservation rule,
  per-section removal lists and review; safety wording is asked first.
- **Conflicts with active initiatives**: aux_controller, imu_i2c,
  hil_automation and code_duplication edit the same READMEs. Each E6 phase
  starts when its area has no open phase PR, or rebases on it.
- **Mermaid renderer**: a build-time browser adds CI time and a toolchain;
  if it cannot follow the themes or costs too much, E4 stops and asks
  (client-side rendering or hand-drawn SVG would be a new decision).
- **Search exclusion**: no ripgrep ignore file is committed (D-29), so
  keeping agents out of `guide/src/content/` relies on the rule in
  `CLAUDE.md`, `docs/agent-workflow.md` and the workflow skills.
- **Starlight upgrades**: a sidebar plugin pins Starlight's version range.
- **One marker for two sites** (D-9): a `/guide` run grows; it may limit
  itself to a topic (`/guide <topic>`) as today.

---

## 15. Questions for phase plans

- E1: how Claude Code's Grep and Glob, Codex and VS Code treat `.rgignore`
  (answered in the E1 PR; dropped in D-29 because VS Code desktop honours
  it).
- E2: which finished initiatives' decisions are cited (inventory), and
  how each bare ID is assigned to its initiative (by file and by matching
  the row's text). Answered in [phase-e2.md](phase-e2.md): only
  multi_controller needs restoring; the assignment rules are its step 3.
- E3: see the [phase plan](phase-e3.md) for the parser, factory tests, shared
  target data, section ownership in `generated.json` and firmware parity
  (D-30–D-33).
- E4: the renderer, the diagram and front-matter rules and the offline
  zip layout are settled in [phase-e4.md](phase-e4.md) (D-37–D-41).
- E5: the theming, the font, the sidebar switch and the source links are
  settled in [phase-e5.md](phase-e5.md) (D-42–D-45).
- E7e: the host settings inventory.
- E8: the list of decision pages.
