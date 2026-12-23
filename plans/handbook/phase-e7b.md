# Engineering Handbook — Phase E7b plan

Write the handbook's Firmware section: how the device's firmware runs,
starts, stops, takes changes, uses memory and updates itself. Design §5
(Firmware row) and §6; the shared rules are in
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together)
(D-59, D-60).

A guide phase, run in a cloud session. No bench. Base `handbook-e7`; one PR.
The orchestrating session holds the phase's decisions, so the choices below
were taken without a round of questions.

## Pages

All in `guide/src/content/docs/handbook/firmware/`.

| Page | Kind | Covers |
|---|---|---|
| `execution-model` | subsystem | The tasks of each platform with core, priority, stack and wake-up; the loop tick; overruns; the hardware watchdog |
| `modules-and-loops` | subsystem | Module types, instances, loops, creation order and tick order, references, what an invalid entry does |
| `startup` | explanation | From reset to running loops, in stages, on the S3 and the H723; partial failures |
| `shutdown-and-reboot` | explanation | The ways a device stops or restarts and what each does first |
| `configuration-changes` | subsystem | How a runtime change is staged and applied by a loop, paused actions, pending edits, refusals while armed |
| `loop-services` | subsystem | Command groups and subscriptions, cross-loop sources, capture, test generation |
| `memory` | subsystem | Where things live on each platform, the RAM estimate, PSRAM and the capture ring, allocation rules |
| `concurrency` | explanation | How tasks share data without a loop ever waiting |
| `performance` | reference | Rates, capacities and budgets that the code checks or the repository records |
| `firmware-updates` | subsystem | Slots, trial and rollback on the S3; staging, loader and journal on the H723 |
| `saved-configuration`, `save-and-power-loss` | exist | Checked against the code; corrected where it differs |

## Decisions

- **Task tables are typed, with their sources listed.** No generated data
  holds the tasks. The table names the platform per value and the page lists
  the files that set the values in `sources:`, so `guide_sync` asks for a
  review when one changes. Settings (rates, limits) stay generated
  (`<SettingsTable>`).
- **`performance` is a reference page with a typed table.** Each row says
  whether it is a limit the code checks or a measurement the repository
  records. Nothing is estimated here.
- **Order in the sidebar:** execution, modules, startup, shutdown, changes,
  saved configuration, save and power loss, loop services, concurrency,
  memory, performance, updates.
- **Safety.** The section says when the loop and the start-up run the
  safety checks, and leaves what they mean to E7f. No page tells the reader
  to move a motor, so none needs the Guide's safety callout.
- **Virtual device:** named only where a reader would otherwise assume the
  board's behaviour; how it runs the core is E7c's.
- **Links to pages of other phases** are left as plain words and listed in
  the PR.

## Steps

1. Plan, roadmap link, draft PR.
2. `execution-model`, `modules-and-loops`, `startup`,
   `shutdown-and-reboot`.
3. `configuration-changes`, the two existing pages, `loop-services`,
   `concurrency`.
4. `memory`, `performance`, `firmware-updates`.
5. Glossary terms (Firmware heading), sidebar group, page count in
   `guide/tests/test_build.py`; every diagram viewed in light and dark.
6. `validate.py affected --base origin/handbook-e7`; PR description.

## Gate

The `guide` check. No `ci:full`, no bench. This container can't download
the browser the guide pins, so the local check uses the preinstalled one;
CI checks with the pinned revision.

## Exit criteria

- The ten new pages follow their templates, with valid `kind:` and
  `sources:`, and the two existing ones agree with the code.
- The guide check passes.
- The PR lists the cross-links to add and any agent doc that disagrees with
  the code.

## Size

About 1500–2500 lines, no split. D 6, I 7.
