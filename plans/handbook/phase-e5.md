# Engineering Handbook — Phase E5 plan

Build the handbook's skeleton: the `/drivelink_v2/handbook/` section with
its own sidebar, the theming of Mermaid diagrams, the front-matter schema
and the sources box, the four generated components, the rules file and one
example page per template. Decisions D-42 to D-45; design §4 to §6 and §15.

A guide phase, run with `/guide` in a local session. No bench.

**Base.** The user asked for this phase to start from
`aux_controller-phase-10a` (#338, code done, bench steps open) instead of
`main`. The PR targets that branch, so its diff holds only E5, and goes to
`main` after #338 has merged. E5 uses nothing from 10a; both change
`guide/src/data/generated.json`, which is regenerated.

## Inputs and decisions

- **Source links (D-42).** The sources box links to `blob/main` in a
  development build and to `v<version>` in a release build. The marker
  `f4a0fa8` predates files the pages describe (`tools/decisions.py`), so
  links to the marker commit would be dead.
- **Sidebar (D-43).** Starlight 0.34.8 has `routeMiddleware`: a middleware
  keeps the sidebar groups of the page's section and rebuilds the previous
  and next links, and a `Sidebar` override shows the switch.
- **Font (D-44).** `@fontsource-variable/inter` (OFL-1.1), Latin subset,
  under its own family name so the Guide's text and hand-drawn diagrams
  keep their font. The renderer loads the same file through its `css`
  option.
- **Rules file (D-45).** Starlight's `docsLoader()` globs every
  `**/[^_]*.md`, and `tools/guide.py` lists the same files as pages, so
  both skip `CLAUDE.md` and `AGENTS.md`.
- **Marker.** It stays: E5 doesn't cover the 28 PRs merged since
  `f4a0fa8`. The regular `/guide` sync does.

## Steps

1. **Schema and rules.** `guide/src/content.config.ts`: `kind:` and
   `sources:` in the schema, the loader filter; `tools/guide.py`: the same
   filter in `doc_slugs` and `check_handbook_pages`. The rules file
   `guide/src/content/docs/handbook/CLAUDE.md` (design §6) with its
   `AGENTS.md` symlink, linked from `guide/CLAUDE.md`. Tests: the kind list
   equals `HANDBOOK_KINDS`; rules files are no pages.
2. **Navigation.** The two sidebars, the switch, previous and next links
   within the section, and a "Section" label on search results
   (`data-pagefind-meta`). Tests: the section logic; the built pages'
   sidebar, switch and label.
3. **Diagrams.** The Mermaid theme (`base`, placeholders, `var(--dg-*)`,
   the derived and literal colours E4 listed), `role="img"`, the font, and
   the figure wrapper that the lightbox enlarges. Tests: in the four
   diagram types no placeholder or literal colour is painted, every swapped
   colour is a defined token, `role="img"` is set.
4. **Components.** `<SettingsTable>` (filters: layer, target, module type),
   `<PlatformMatrix>`, `<DecisionIndex>`, `<WorkInProgress>` and the
   sources box. Every row is in the HTML, so tables read without
   JavaScript. Tests: row counts against `generated.json`; filter logic.
5. **Pages.** Landing; How to read the handbook (overview); Saved
   configuration (subsystem); How a SAVE survives power loss (explanation);
   Two documentation systems (decision); Settings reference, Platform
   comparison, Decision index and Work in progress (reference, generated);
   Glossary (a starter that E7a extends).
6. **Check and record.** Preview in light, dark and mobile widths; design
   §4 and §15; notes for E7a to E8; `generated.json`.

## Gate

Only what the affected checks don't cover:
- The changed `guide` check runs once on Windows with Chromium
  (`DRIVELINK_REQUIRE_CHROMIUM=1`).
- No `ci:full`, no bench.

## Exit criteria

- The Guide and the Handbook each show their own sidebar and the switch;
  search results name their section.
- Mermaid diagrams follow the light and dark themes and pass the D-38
  check.
- Each of the five templates has an example page that follows the rules
  file, and each has valid `kind:` and `sources:`.
- The four generated components render the data of `generated.json`.
- `python tools/validate.py --only guide` passes on Windows.

## Size

About 2200–2800 changed lines, no split. D 6, I 9.
