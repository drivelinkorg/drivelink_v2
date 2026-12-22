# Engineering Handbook writing rules

These rules cover the pages in this folder. [guide/CLAUDE.md](../../../../CLAUDE.md)
holds the rules for the whole site (who edits it, safety callouts, hand-drawn
diagrams, `<Incomplete>`, internal links); its reader and walkthrough rules
are for the Guide. The site build skips this file (handbook/D-45).

**Reader:** someone who extends, ports, debugs or integrates DriveLink and
wants to understand how it works without reading the code. They may be new to
embedded systems.

## Facts

- Take facts from the code and the agent docs, never from memory or from the
  Guide. If an agent doc disagrees with the code, stop and report it; the fix
  is a `/change` on the agent doc.
- Describe `main`. No phase IDs and no dates in prose. Plans appear only on
  the generated Work in progress page.
- Restate in your own words. Never tell the reader to read an agent doc to
  follow the page.
- Name no local paths, bench host names or credentials: the site is public.

## Front matter

- `title`, `description`, `kind` and `sources` on every page; only `index.mdx`
  of this folder may leave out `sources`.
- `kind` is `overview`, `subsystem`, `explanation`, `reference` or `decision`.
- `sources` lists the tracked files or folders the page describes. List what
  would make the page wrong if it changed, and no more: `guide_sync` asks for
  a review of the page whenever one changes. The page shows the list as its
  Sources box, so don't write one by hand.

## Page templates

One page has one subject. Split it above about 1500 words. Leave out a
section that has nothing to say.

| Kind | Sections, in order | Example |
|---|---|---|
| Overview | What it is in three sentences; a diagram; the parts and how they relate; where to go next | `how-to-read.mdx` |
| Subsystem | Summary; Where it fits (diagram); How it works; Configuration (a generated excerpt); Limits and failures; Platform differences; Decisions; Related pages | `firmware/saved-configuration.mdx` |
| Explanation | One question, answered with a sequence diagram and prose | `firmware/save-and-power-loss.mdx` |
| Reference | How to read the table, then the generated table | `configuration/settings.mdx` |
| Decision | Status and the rows it summarises; Context; Decision; Alternatives considered; Consequences; Related pages | `decisions/two-documentation-systems.mdx` |

## Style

- Plain English, short sentences, present tense. Explain a term on first use
  or link the [glossary](glossary.mdx).
- Put a unit after every number. Names, ranges, defaults and codes come from
  a generated component, not from typed text.
- Code identifiers go in backticks, as names the reader will meet. No page
  needs code to be followed.
- Cite a decision by its qualified ID, linked to its row:
  `[imu_i2c/D-3](/drivelink_v2/handbook/decisions/#imu_i2c-D-3)`.

## Diagrams

- Sequence, state, flow and class diagrams are `mermaid` fences. Start each
  with its type, then `accTitle:` (the caption readers see) and `accDescr:`
  (what the picture says, for people who can't see it).
- Don't set colours or themes (`classDef`, `style`, `linkStyle`, `rect`,
  `%%{init}%%`): the build refuses them, because the diagram would not follow
  the light and dark themes. A new diagram type first needs a fixture in
  `guide/tests/mermaid.test.mjs` and an entry in
  `guide/src/markdown/mermaid.mjs`.
- Use a hand-drawn component for an architecture overview, a pinout or a
  board.

## Generated components

| Component | Shows |
|---|---|
| `<SettingsTable groups={[...]} names={[...]} />` | Settings; without props, all of them with filters |
| `<PlatformMatrix />` | Hardware, links and module types per platform |
| `<DecisionIndex />` | Every decision row; anchors are the ID with `/` as `-` |
| `<WorkInProgress />` | Unfinished initiatives and their open phases |
| `<ProtocolModules />`, `<ProtocolCodes />` | Module types and codes |

Register each page in the Handbook groups of `guide/astro.config.mjs`.
