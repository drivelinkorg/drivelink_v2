# Engineering Handbook — Phase E8 plan

Write the handbook's decision pages: for the choices that shaped DriveLink's
architecture, the problem, the options, the choice and what it costs. Design
§5 (Decisions row), §6 (decision template) and §7; the shared rules are in
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together)
(D-59, D-60).

A guide phase, run in a cloud session. No bench. Base `handbook-e7`; one PR.
The orchestrating session holds the phase's decisions, so the choices below
were taken without a round of questions.

## Pages

28 new pages in `guide/src/content/docs/handbook/decisions/`, 29 with the
example page `two-documentation-systems`. `mc` is `multi_controller`. "Record"
is a design record outside the logs (see Decisions).

| Page | Summarises |
|---|---|
| `self-describing-device` | mc/D-11, D-28, D-29 (against D-8); record: firmware architecture |
| `definitions-in-yaml` | mc/D-18, D-81, D-96, D-125; record: firmware architecture |
| `loops-in-the-layout` | mc/D-10, D-89; record: firmware architecture |
| `staged-changes` | record: firmware architecture; imu_i2c/D-15 as an example |
| `layers-and-targets` | mc/D-4, D-7, D-13, D-31, D-32, D-40, D-118 |
| `no-wire-compatibility` | mc/D-15, D-66, D-69, D-115; imu_i2c/D-30 |
| `board-capabilities` | mc/D-17, D-21, D-26, D-27, D-40, D-41, D-82 |
| `explicit-pins-and-units` | mc/D-12, D-19, D-22, D-23, D-68, D-87 |
| `host-planner` | mc/D-20, D-24, D-128, D-129, D-130 |
| `two-saved-generations` | mc/D-43, D-69, D-112; record: firmware architecture |
| `link-trial` | mc/D-49, D-169, D-170; record: runtime settings |
| `usb-host-link` | mc/D-2, D-32, D-35, D-79, D-105 |
| `usb-loss-disarms` | mc/D-36, D-73, D-106, D-114 |
| `stm32h723-runtime` | mc/D-0b, D-44, D-45, D-46, D-109, D-111, D-119 |
| `stm32h723-updates` | mc/D-14, D-42, D-71, D-107, D-140 to D-145 |
| `shared-timers` | mc/D-67, D-158 |
| `no-text-console` | mc/D-38, D-39, D-100, D-101, D-123 |
| `image-identity` | mc/D-48, D-99, D-116 |
| `esp32s3-images` | record: ESP32-S3 images |
| `aux-controller` | mc/D-25, D-97; aux_controller/D-6, D-11; `plans/aux_controller/design.md` §2 |
| `aux-updates` | aux_controller/D-24, D-27, D-29, D-30, D-37 to D-40 |
| `one-imu-type` | imu_i2c/D-3, D-4, D-27, D-28 |
| `mpu6050-driver` | imu_i2c/D-1, D-2, D-12, D-16, D-19 |
| `agent-and-leases` | record: host architecture |
| `virtual-device` | mc/D-54; imu_i2c/D-5, D-6, D-23, D-39, D-40; record: firmware architecture |
| `hil-fixture` | mc/D-0c, D-53, D-155; `plans/hil_automation/decisions.md`, whose decisions have no numbers |
| `duplication-gate` | code_duplication/D-6, D-12, D-18, D-22, D-23 |
| `one-version` | aux_controller/D-40, imu_i2c/D-30; record: host architecture |

Every candidate of design §7 has a page. Left out: workflow choices (branches,
bench order, phase splits), pin assignments, planned work that isn't on `main`
yet (sensor fusion, the MPU6050's FIFO), and choices with no recorded
alternative that a section page already states.

## Decisions

- **Design records as sources.** The founding choices (self-description, loops,
  saved generations, the agent) predate the numbered logs. Their reasons are in
  the retired design records that `docs/architecture.md` links for "why it is
  this way" and in the deleted `esp32s3_images` design. A page that rests on
  one says so in its **Summarises** line and links the file at a fixed commit.
  Chosen over leaving those pages out, since design §7 names them, and over
  pages without reasons.
- **Only recorded reasons.** A page gives an alternative or a reason only when a
  row, a design record or an agent doc gives it. Where the record names the
  alternative without a reason, or neither, the page says so.
- **What holds today.** The Decision section is checked against the code. An
  older choice appears as history under the alternatives, with the row that
  replaced it.
- **Short pages.** About 300 to 600 words. The mechanism is on the section
  pages; a decision page links there.
- **Sidebar.** One flat "Decisions" group in the order of the table, after the
  index. A nested group would need a change to the sidebar code that belongs to
  no phase.
- **Few diagrams.** Only where the choice is a shape or an order that prose
  tells badly. The section pages have the detailed ones.
- **`sources:`** lists the decision log and the agent doc or code that would make
  the Decision section wrong if it changed, not the retired records (they are
  no tracked files).
- **Queued ARM.** `safety-model` holds the wording; no decision page presents it
  as decided.

## Steps

1. Plan, roadmap link, draft PR.
2. Architecture and hardware allocation (the first nine pages).
3. Configuration, STM32H723 and image pages (the next ten).
4. Aux, IMU, host, test and repository pages (the last nine).
5. Sidebar, glossary, page count; every diagram viewed in light and dark.
6. Every cited row and every "today" statement checked again;
   `validate.py affected --base origin/handbook-e7`; PR description.

## Gate

The `guide` check. No `ci:full`, no bench. This container can't download the
browser the guide pins, so the local check uses the preinstalled one; CI
checks with the pinned revision.

## Exit criteria

- 28 pages in the decision template, with valid `kind:` and `sources:`, each
  cited row linked to its anchor in the index.
- The guide check passes.
- The PR lists the cross-links to add, agent docs that disagree with the code,
  and decisions worth a row.

## Size

About 1800–2800 lines, no split. D 6, I 7.
