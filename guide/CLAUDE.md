# DriveLink guide writing rules

Only a guide session edits this folder: run the `/guide` skill
([agent workflow](../docs/agent-workflow.md#guide)). It finds what changed on
`main` since `synced.json` and moves that marker in its PR. Implementation
work leaves the guide alone, apart from the generated
`src/data/generated.json` and the smallest fix that keeps the guide
building.

Other sessions don't read the human content (`src/content/`,
`src/components/diagrams/`, `screenshots.json`); see the root rules.

The pages under `src/content/docs/handbook/` are the Engineering Handbook, with
other readers and page templates: follow the
[handbook rules](src/content/docs/handbook/CLAUDE.md) there.

Write for someone with the released packages and no prior embedded or ROS experience. Use plain English, second person and short sentences. Give each walkthrough one task, its prerequisites and an observable outcome. Organize reference pages by subject and troubleshooting pages by symptom.

- Give each step an observable result. Copy labels and messages from the
  running product. Explain each term on first use or link to the glossary.
- Put copyable commands in fenced blocks with no prompt or output. Try them
  with the shipped packages. Keep Windows/Ubuntu and Lyrical/Jazzy choices
  together using Starlight `<Tabs>` / `<TabItem>`. Use generated protocol
  components (`<ProtocolModules>`, `<ProtocolCodes>`) for reference tables and
  short, meaningful link labels.
- Put a `<Aside type="danger" title="Safety">` callout before anything that can
  move a motor. Include wheels off the ground, a current-limited supply, a low
  duty cap and a hand on the power switch. Use `<Aside type="caution"
  title="Warning">` before anything that erases settings.
- Add GUI screenshots through `guide/screenshots.json` and `<GuiScreenshot
  scenario="..." />`. Write alt text about the information the picture conveys.
  The build pairs light and dark 1920×1080 images and renders a placeholder
  locally when screenshots are not staged. Use `<PhotoSlot>` for physical
  hardware photos under `guide/public/images/`.
- Put hand-authored inline SVG diagrams in `guide/src/components/diagrams/`.
  Bind every fill, stroke and text color to `var(--dg-*)` tokens (no hardcoded
  theme colors) and give every `<defs>` ID (`<marker>`, `<pattern>`,
  `<linearGradient>`) a component-unique prefix so multiple diagrams on one
  page never collide.
- The guide describes `main`, the next release. A build that is not a
  release build shows a site-wide banner saying so
  (`src/components/Banner.astro`); release builds drop it. Don't write
  "next release" notes on single pages.
- Write up a feature that is only partly done with what works today, and
  mark it with `<Incomplete>` (`src/components/Incomplete.astro`): a
  **Works today** list, then a **Not yet** list naming what is missing. Name
  no dates and no phase IDs. Give a whole page that covers such a feature
  `badge: { text: 'Incomplete', variant: 'caution' }` in its sidebar entry.
  Remove the marker in the guide update after the feature is finished on
  `main`.
- Add `.mdx` pages under `guide/src/content/docs/`, register non-index pages in
  `guide/astro.config.mjs` (`sidebar`), and keep page paths and headings
  stable. Use `/drivelink_v2/.../` trailing-slash paths for internal links.
  Keep scripts, styles, fonts and images local. Release assets and official
  documentation can be links.

From the repository root, ensure Python 3 with PyYAML and Node 22 (`node`,
`npm`) are installed (`sudo sh tools/setup_linux.sh guide` on Ubuntu, which
also adds the browser's libraries) and install the dependencies and the
Chromium that renders Mermaid once with `python tools/dev.py guide setup`
(`python tools/doctor.py --for guide` checks them). Run
`python tools/validate.py --only guide` for routine validation, or
`python tools/guide.py serve` to preview the built guide (or
`python tools/guide.py prepare` followed by `npm --prefix guide run dev` while
editing). See [Development](../docs/development.md) for setup and release
inputs.
