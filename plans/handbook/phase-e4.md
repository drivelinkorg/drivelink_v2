# Engineering Handbook — Phase E4 plan

Build the tooling the handbook relies on before E5 writes its first page:
the build-time Mermaid renderer and its headless browser in setup and CI,
the handbook rules in `tools/guide.py check`, the "Handbook pages to review"
list in `tools/guide_sync.py status`, the PR preview artifact and the
offline zip. No handbook page exists yet, so every check is tested with
fixtures. Decisions D-37 to D-41; design §4, §10, §11 and §15.

Part 1 runs in a cloud session. Part 2 runs in a local session on the
Windows development PC (D-12); the PR stays a draft until it passes. No
bench.

## Inputs and decisions

- **Renderer (D-37).** `rehype-mermaid` with the `inline-svg` strategy:
  the official Mermaid in Playwright's Chromium, one inline `<svg>` per
  fence, `accTitle`/`accDescr` emitted as `<title>`/`<desc>`. Its `dark`
  option works only for the `img-*` strategies, and a `<picture>` media
  query wouldn't follow Starlight's `data-theme` toggle anyway, so E5 binds
  colours by rendering with placeholder colours under `theme: 'base'` and
  replacing them with `var(--dg-*)`. E4 proves that swap is possible. If it
  isn't, or rendering costs more than the 3-minute budget (design §12),
  the session stops and asks (design §14). Checked against the
  rehype-mermaid README on 2026-12-21: strategies `img-png`, `img-svg`,
  `inline-svg` (default), `pre-mermaid`; `dark` only for `img-png` and
  `img-svg`; Playwright with `npx playwright install --with-deps chromium`;
  default `fontFamily` `arial,sans-serif`, custom fonts through the `css`
  option. The rejected browser-free `beautiful-mermaid` covers six diagram
  types and documents no accessibility output.
- **Where E4 stops.** E4 adds the dependency and the plugin with the
  default theme; E5 adds the theming, the font, the handbook section and
  its pages. With no `mermaid` fence on the site the plugin renders
  nothing, so the built Guide doesn't change.
- **Diagram rule (D-38).** In the built HTML, every `<svg>` on a page under
  `handbook/` (Mermaid output and hand-drawn components) has `role="img"`,
  a title (`<title>`, `aria-label` or `aria-labelledby`) and a description
  (`<desc>` or `aria-describedby`). The Guide's pages are not checked.
- **Front matter (D-40).** Every page under
  `guide/src/content/docs/handbook/` has `kind:` (`overview`,
  `explanation`, `subsystem`, `reference`, `decision`) and a non-empty
  `sources:` list of tracked repository files or directories; only the
  section landing page `handbook/index.mdx` may omit `sources:`. E5's
  Starlight schema (`guide/src/content.config.ts`) uses the same kind list.
- **Offline zip and preview (D-39).** `apt-publish` packs the release guide
  it already builds into `drivelink-docs-<version>.zip`, uploads it to the
  tag's release and adds its line to `SHA256SUMS`. `docs.yml` uploads the
  built site on pull requests as the `guide-site` artifact, kept 14 days.
- **Pointer (D-41).** The link from `guide/CLAUDE.md` to the handbook's
  rules file moves to E5, which writes the file; a link to a missing file
  would fail `test_agent_docs` in `gen`.
- **Runners.** Every guide CI job runs on amd64 only: the `docs.yml`
  build, `guide-preview` and `apt-publish` on `ubuntu-24.04`. The browser
  setup therefore needs no `arm64` run and the PR gets no `ci:full`.

## Part 1 (cloud session)

1. **Renderer.** Add `rehype-mermaid` and `playwright` to
   `guide/package.json` (pinned in `package-lock.json`), and the plugin to
   `guide/astro.config.mjs` (`markdown.rehypePlugins`, `inline-svg`, the
   default theme). Add `guide/tests/mermaid.test.mjs` (run from
   `guide/tests/test_build.py` like the lightbox test) that renders one
   fixture each of a flowchart, sequence, state and class diagram through
   the plugin and checks:
   - each output is an inline `<svg>` with `<title>` and `<desc>` from the
     fence's `accTitle`/`accDescr`, and `role="img"` (or the attribute E5
     must add, recorded in the PR if Mermaid doesn't emit it);
   - with `theme: 'base'` and distinct placeholder colours in
     `themeVariables`, every fill, stroke and text colour in each SVG is a
     placeholder, `none` or `transparent`; any colour Mermaid derives on its
     own is listed in the test and the PR, so E5 knows which variables to
     set;
   - the render time of the fixtures, printed, and the fonts Chromium used.
   Tests: the new Node test; `guide/tests/test_build.py` passes; the Guide
   builds unchanged.
2. **Browser setup.** One install path everywhere:
   - `python tools/dev.py guide setup` runs `npm --prefix guide ci` and
     `npx --prefix guide playwright install chromium` (as the user, the
     browser in Playwright's default cache).
   - `tools/setup_linux.sh guide` installs Chromium's system libraries
     (Playwright's `install-deps chromium`, or the fixed list it uses), and
     `--check guide` reports them.
   - `tools/doctor.py --for guide` reports a missing Chromium with the fix
     command; `plan_guide` in `tools/validation/plans.py` raises
     `Unavailable` with the same fix.
   - Docs: [docs/development.md](../../docs/development.md) (guide build
     section, toolchain table, CI section, guide row of the checks table)
     and the setup sentence in `guide/CLAUDE.md`.
   Follow the drivelink-tooling skill; trace every caller of
   `setup_linux.sh guide` and `dev.py guide`.
   Tests: `tools/tests/` coverage for the dev, doctor and plan changes.
3. **CI.** In `docs.yml` and the `ci.yml` guide jobs (`guide-preview`,
   `apt-publish`): install Chromium after `npm ci` through the step-2
   commands, with `actions/cache` on the browser cache keyed on the
   Playwright version in `guide/package-lock.json`. `docs.yml` uploads the
   built site on `pull_request` as `guide-site` (`include-hidden-files`,
   `retention-days: 14`). Record in the PR the browser install time with
   and without the cache, the guide build time before and after, and the
   per-diagram render time extrapolated to about 150 diagrams.
   Tests: the CI runs themselves; `python tools/validate.py --affected
   origin/main` lists the jobs.
4. **Guide check.** In `tools/guide.py`, a handbook check called from both
   `check` and `build`:
   - front matter (D-40) read from the `.mdx` sources with PyYAML: `kind:`
     in the list, `sources:` present except on the landing page, each path
     tracked in git (`git ls-files`);
   - the diagram rule (D-38) in `check_site`, for pages under `handbook/`,
     with an error that names `accTitle`/`accDescr`.
   With no handbook folder the check passes. Tests: `guide/tests/
   test_build.py` with fixture sites (a compliant SVG, a missing title, a
   missing description, an SVG outside `handbook/` ignored) and fixture
   content trees (bad kind, missing or empty sources, a dead path, the
   landing page exemption).
5. **Sync list.** `tools/guide_sync.py status` adds "Handbook pages to
   review": each handbook page whose `sources:` paths (files, or
   directories by prefix) changed between the marker and the base, with the
   PRs whose first-parent commits touched them, from the same git runner.
   Pages read from the base commit (`git show`), so the list matches what
   is on `main`. Tests: `tools/tests/test_guide_sync.py` with a fake runner
   (file and directory sources, no change, a page with several PRs, no
   handbook folder).
6. **Offline zip.** `python tools/guide.py zip --site DIR --out FILE` packs
   `drivelink-docs-<version>/` with `drivelink_v2/` (the site), a root
   `index.html` that redirects to `drivelink_v2/`, and a short `README.txt`
   (`python -m http.server 8000`, then open
   `http://localhost:8000/drivelink_v2/`). It runs `check_site` on the
   input, refuses apt paths, and writes sorted entries with fixed
   timestamps (`SOURCE_DATE_EPOCH`) so a rebuild gives the same bytes. In
   `apt-publish`, after the release build: zip the site, `gh release
   upload` it, and add its `sha256sum` line to the release's `SHA256SUMS`
   (download, append, upload with `--clobber`). Document it in
   docs/development.md. Tests: `guide/tests/test_build.py` zips a fixture
   site, unzips it, runs `check_site` on the `drivelink_v2/` tree, checks
   the redirect and the byte-identical rebuild.
7. **Workflow docs.** The `/guide` skill and the Guide section of
   [docs/agent-workflow.md](../../docs/agent-workflow.md) cover the
   handbook (D-9): `guide_sync` lists handbook pages to review, `/guide`
   plans their changes with the user with the Guide's, and handbook pages
   follow the handbook's own rules file once E5 writes it (named as a path,
   not a link, until then). Update the `.agents/skills/guide` stub only if
   the description changes.

Before pushing: `python tools/validate.py --only guide` (if the cloud can
install Chromium; otherwise say so and leave it to CI) and
`python tools/validate.py affected`.

## Part 2 (local session, Windows development PC)

Run with `/phase handbook E4` in a local session on the branch; it resumes
from the first unticked step.

- **L1.** `python tools/dev.py guide setup`, `python tools/doctor.py --for
  guide`, then `python tools/validate.py --only guide` once on Windows
  (D-12). Fix what fails and push.
- **L2.** Build the site and a zip (`python tools/guide.py build`,
  `python tools/guide.py zip --site build/guide --out
  build/drivelink-docs.zip`), unzip it outside the repo, serve it with
  `python -m http.server 8000` from the unzipped folder, and check that the
  root redirects to `/drivelink_v2/`, pages, assets and search work.

## Gate

Only what the affected checks don't cover:
- Workflow changes select every CI job in `amd64`; no `ci:full` (every
  guide job is amd64 only).
- The changed `guide` check runs once on Windows (L1).
- The release job's zip upload runs only at a `v*` tag; the zip command is
  unit tested and L2 serves a local zip. The first tag after this PR
  checks the upload.

## Exit criteria

- A `mermaid` fence renders at build time to an inline SVG with title and
  description, in CI and on Windows; the placeholder-colour test passes or
  lists the derived colours for E5.
- The guide build time stays within the 3-minute budget for the renderer,
  with the numbers in the PR.
- `tools/guide.py check` enforces D-38 and D-40 and passes on today's
  site; `guide_sync status` prints the handbook list.
- `docs.yml` uploads `guide-site` on PRs; `apt-publish` attaches the zip
  and its checksum at a tag; a local zip serves under `/drivelink_v2/`.
- The `/guide` skill and `docs/agent-workflow.md` cover the handbook.
- L1 and L2 pass.

## Size

About 1300–1800 changed lines (tests and docs included). D 6, I 7.
