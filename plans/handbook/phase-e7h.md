# Engineering Handbook — Phase E7h plan

Write the Testing and delivery section of the handbook: how a change is
tested, from native tests to a board on the bench, and how it becomes a
package and a release. Design §5 (Testing and delivery row) and §6.

A guide phase, run in a cloud session on the integration branch `handbook-e7`
under [Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together).
The orchestrating session holds the decision making for the user, so the open
choices below were taken in this plan. No bench, no photos.

## Pages

All in `guide/src/content/docs/handbook/testing/`:

| Page | Kind | Subject |
|---|---|---|
| `test-layers` | overview | The four layers (native, virtual device, hardware in the loop, by hand), what each finds and misses, and which runs when |
| `hil` | subsystem | The bench runner and its pytest suite: inventory, locks, preflight, images, suites, evidence, recovery |
| `fixture` | subsystem | The RP2350 test fixture: what it captures and generates, reset lines, self-qualification, pin policy |
| `ci` | subsystem | The checks, how `--affected` picks them, the jobs, images and caches, what must pass |
| `duplication` | subsystem | The gate, its baseline and categories, the nightly and deep reports |
| `packaging` | subsystem | What is packaged for whom, how each package is built and checked, the signed apt repository |
| `releases` | subsystem | The one version number, build suffixes, and the steps from a tag to published files |
| `development-tools` | overview | The scripts in `tools/`: set-up, launcher, checks, generators, bench and documentation tools |

## Decisions taken here

1. **The fixture gets a page of its own.** The runner is about a safe
   unattended run; the fixture is an instrument with its own firmware and
   protocol. Together they pass the 1500-word limit. `hil` keeps a short
   section and links to it.
2. **Tables of checks, jobs and suites are written by hand and grouped**, not
   listed name by name. `generated.json` has no data for them, and adding a
   section is tool work outside a guide phase. A group and what it proves
   stays true when a job is split; the page lists `tools/validation/` and
   `ci.yml` as sources, so `guide_sync` asks for a review.
3. **Job names, triggers, labels, limits and counts come from the workflows
   and `tools/`**, and `docs/development.md` is only cross-checked against
   them. A disagreement goes in the PR.
4. **The bench is described as a kind of set-up.** No host, port, serial
   number, path, inventory value or private repository is named, although the
   bench docs hold some. The fixture's own pin roles are described by
   function, not as a wiring table: the wiring belongs to one bench.
5. **The approval rules for driving pins are restated with their conditions
   and nothing is added.** They are the project's safety rules; a doubt about
   one stops that point and goes in the PR.
6. **`<Incomplete>`** marks the HIL page (what the fixture can't do yet) and
   the H723 firmware package, which is built and not released. The badge goes
   on `hil` and `fixture`.
7. **Images, licence notices and the virtual device's simulation** get a
   sentence and a link to the Platforms pages that explain them.

## Steps

1. Plan, roadmap link, draft PR.
2. `test-layers`, `ci`.
3. `hil`, `fixture`.
4. `duplication`.
5. `packaging`, `releases`.
6. `development-tools`, glossary terms.
7. Every diagram looked at in the built pages, light and dark; the guide
   check; `affected` against `origin/handbook-e7`.

Each page is registered in the sidebar and counted in
`guide/tests/test_build.py` when it is written, so the site builds at each
push.

## Gate

The `guide` check only. No `ci:full`, no bench.

## Exit criteria

- The eight pages follow their templates, with valid `kind` and `sources`.
- Every job name, trigger, label and limit named on a page is in the
  workflows or `tools/` on this branch.
- No bench host, port, serial number, path or inventory value on any page.
- Every diagram reads in light and dark.
- Agent-doc mismatches, links to add later and decisions worth a row are in
  the PR.

## Size

About 1200–1800 changed lines, no split. D 5, I 6.
