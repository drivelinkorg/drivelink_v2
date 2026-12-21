---
name: jscpd
description: Copy-paste detector for 220+ languages. Detect exact, renamed and near-miss duplicated code, measure duplication percentages, and find refactoring hotspots with the codebase summary.
---

# jscpd

> Copied from [kucherenko/jscpd](https://github.com/kucherenko/jscpd) at tag `v5.4.4`,
> `skills/jscpd/SKILL.md`, under the MIT licence in `LICENSE` beside this file.
> Changed for DriveLink (code_duplication/D-24):
> - Commands run `python tools/dup.py jscpd -- ...` in place of the upstream npx command, without the options `tools/dup/jscpd.json` sets (the Quick Start's `--ignore`, `--format` and `--ignore-identifiers --min-tokens 70` examples are gone; a `--ignore-literals` example takes the renamed pass's place).
> - Added "In this repo": the config and how `--ignore` replaces its list, the gate and baseline in place of jscpd's gating, acting only when CI flags a copy or the task asks (code_duplication/D-12), the MCP server, and asking before the model download.
> - The renamed-clone notes say the config already reports renamed copies; the conservative settings drop `--min-tokens 70` (the repo uses 50, code_duplication/D-22) and point at code_duplication/D-29; the gating advice points at `python tools/dup.py gate`; the `--baseline` advice points at `tools/dup/baseline.yaml`.
> - The configuration section points at `tools/dup/jscpd.json` instead of a new `.jscpd.json`.
> - The `--compare` examples pass a reporter (the config's json and sarif would apply otherwise) and write under `build/`.
> - The lines that installed the other skills with npx became links to the skills beside this one.
> Update it from the same path when the jscpd pin in `tools/requirements-dev.txt` moves.

Copy-paste detector for programming source code, supports 220+ languages. Use this skill to run jscpd and understand its output.

## In this repo

- Run jscpd as `python tools/dup.py jscpd -- ARGS`, never through npx or a bare `jscpd`. It finds the pinned jscpd 5.4.4 and adds the repo's settings, `tools/dup/jscpd.json` (formats, ignored vendored and generated code, 50 tokens, 5 lines, `ignoreIdentifiers: consistent`, json and sarif reporters), unless ARGS give `--config`. Leave those settings alone on the command line, so what you see matches the gate; pass `--reporters` for other output and a path for a narrower scan. Write reports under `build/` (ignored by Git).
- The repo's own duplication check is `python tools/dup.py gate` against `tools/dup/baseline.yaml` (exact and renamed copies); `nightly` and `deep` add near-miss and semantic copies as reports only ([tools/dup/README.md](../../../tools/dup/README.md), [design](../../../plans/code_duplication/design.md)). Use none of jscpd's own gating (`--threshold`, `--fail-on-new-clones`, `--baseline`).
- During a task, act on duplication only when CI flags it (a failing gate, a finding on your own PR) or the task asks for a reduction (code_duplication/D-12). Otherwise report what you found and leave the code as it is.
- An `--ignore` on the command line replaces the config's whole ignore list (checked with jscpd 5.4.4), so vendored and generated code comes back unless you repeat its entries. Narrow a scan with a path or `--pattern` instead.
- The `jscpd` MCP server (`.mcp.json`, `python tools/dup.py mcp`) answers the same questions inside an agent session: `check_duplication` for a snippet, `get_file_clones` for a file, `get_statistics`, `compare_folders`. It looks for exact and renamed copies unless a call names other kinds.
- The embedding model is 548 MB. Ask the user before the first download (`python tools/dup.py jscpd -- --semantic-download`); jscpd keeps it, and the vectors, in `JSCPD_CACHE_DIR` or the platform's cache folder, where `python tools/dup.py deep` finds it too.

## Quick Start

```bash
# The gate's kinds, exact and renamed copies, with the repo's settings; ai is the compact output for agents
python tools/dup.py jscpd -- --reporters ai <path>

# Renamed copies that also differ in constants (Type-2, noisier). Review each hit before acting on it.
python tools/dup.py jscpd -- --reporters ai --ignore-literals <path>

# Copies with a few edited lines or the same function structure (Type-3, "similar", noisier still).
# Keep the settings tight.
python tools/dup.py jscpd -- --reporters ai --max-gap-lines 1 --similarity <path>

# Where to refactor first: clone list plus a hotspot summary
python tools/dup.py jscpd -- --reporters ai --summary <path>

# Most complex files only, without clone detection
python tools/dup.py jscpd -- --complexity --reporters ai <path>
```

## AI Reporter Output Format

The `ai` reporter produces compact, token-efficient output designed for agent consumption:

```
Clones:
src/ foo.ts:10-25 ~ bar.ts:42-57
src/utils/helpers.ts:100-120 ~ src/utils/other.ts:5-25
src/cart/ basket.js:1-9 ~ cart.js:1-9 (renamed)
src/api/ save-account.js:1-12 ~ save-user.js:1-11 [~0.91 gap]
src/billing/ orders.ts:1-14 ~ refunds.ts:1-15 [~0.85 ast]
---
5 clones · 4.2% duplication
```

Each line represents one clone pair:
- **Same file**: `path/file.ts 10-25 ~ 45-60` (shared path shown once)
- **Same directory**: `shared/prefix/ file-a.ts:10-25 ~ file-b.ts:42-57` (common prefix factored out)
- **Different paths**: `path/a.ts:10-25 ~ path/b.ts:42-57`

A suffix tells the **kind** of clone; no suffix means an exact copy:
- `(renamed)`: the two blocks differ only in identifier names, literal values or annotations (Type-2). Only appears with `--ignore-identifiers`, `--ignore-literals` or `--ignore-annotations`; this repo's config sets `ignoreIdentifiers: consistent`, so every run with it reports them.
- `[~0.91 gap]`: two exact clones merged across up to `--max-gap-lines` unmatched lines (Type-3). The number is matched tokens over the merged span.
- `[~0.85 ast]`: two functions whose normalized syntax trees share at least `--similarity` of their subtrees (Type-3). The number is that share. The names of called functions and methods and the operators count, local names and literal values do not, so a renamed copy with other constants scores 1 and a copy that calls other methods scores lower. A name still has to stand for one name on the other side: a copy that swaps the roles of two names scores lower.

## Options

`tools/dup/jscpd.json` already sets `--format`, `--ignore`, `--min-tokens`, `--min-lines`, `--ignore-identifiers` and the reporters; pass the others as you need them.

| Option | Description |
|--------|-------------|
| `--reporters ai` | Use the AI-optimized reporter (compact clone list for agents) |
| `--reporters html` | Generate HTML report |
| `--reporters json` | Output JSON report |
| `--min-tokens N` | Minimum tokens to consider a duplication (default: 50) |
| `--min-lines N` | Minimum lines to consider a duplication (default: 5) |
| `--threshold N` | Exit with error if duplication % exceeds N |
| `--ignore "glob"` | Ignore patterns (comma-separated) |
| `--format "list"` | Limit to specific languages (e.g. `typescript,javascript`) |
| `--cross-formats "groups"` | Detect clones across related formats (e.g. `javascript,typescript` or the `js-ts` preset) |
| `--ignore-identifiers` | Treat all identifiers as equal, so blocks that differ only in variable, function or type names match (Type-2, reported as `renamed`); a name must stand for one name on the other side, so look-alikes with another data flow stay out, while a field and a local of one text are two names, so `this.url = url` still matches `this.url = link` (`--ignore-identifiers=blind` matches any names) |
| `--ignore-literals` | Treat all string literals as equal and all numeric literals as equal (Type-2) |
| `--ignore-annotations` | Drop `@Name` / `@Name(...)` annotations and decorators before matching, in languages where `@` means one (Type-2) |
| `--max-gap-lines N` | Merge clones of one file pair separated by at most N unmatched lines into one `similar` clone (Type-3, default: 0 = off) |
| `--similarity [RATIO]` | Report pairs of functions whose normalized syntax trees share at least RATIO of their subtrees, in `(0, 1]`, as `similar` clones (Type-3, 0.8 without a value). JavaScript, TypeScript, Python, Java, Kotlin, Scala, C#, Go, Rust, C, C++, PHP, Ruby, Swift and Clojure; test files are left out |
| `--min-nodes N` | The fewest nodes of a normalized syntax tree a function needs for `--similarity` (default: 20) |
| `--summary` | Append a codebase summary: top files/folders by tokens, lines, size, complexity, with duplication share |
| `--summary-top N` | Number of entries in each summary top list (default: 10) |
| `--summary-by metric` | Summary ranking metric: `tokens`, `lines`, `size`, `complexity` (default: `tokens`) |
| `--kind list` | Report only these clone kinds: `exact`, `renamed`, `similar`, `gap`, `ast` (never enables a detector) |
| `--complexity` | Complexity tables only, without clone detection (reporters: console, ai, json) |
| `--dead-code` | Find unused files, exports, module-private declarations and imports — JavaScript, TypeScript, JSX, TSX, Vue, Svelte, Astro, Python. Each finding carries a 0-100 confidence score |
| `--dead-code-categories list` | Limit `--dead-code`/`--dashboard` to categories: `unused-file`, `unused-export`, `unused-symbol`, `unused-import` |
| `--min-confidence N` | Floor for `--dead-code`/`--dashboard` findings, 0-100 (default: 60) |
| `--entry "glob"` | Extra entry points for dead-code analysis, beyond what's inferred from `package.json`/`pyproject.toml`/framework conventions |
| `--include-tests` | Count test-only usage as "used" for dead-code analysis (excluded by default) |
| `--include-entry-exports` | Also flag an entry file's own unused exports (excluded by default: its exports are the public API) |
| `--dashboard` | One screen: health badge, project size and largest code files, duplication, complexity, dead code (JS/TS/Python); `-r json` writes `jscpd-dashboard.json` |
| `--health` | Project health badge only: 0-100 score and grade from duplication, dead code and complexity (`-r ai` one line, `-r json`, `-r badge`) |
| `--health-input FILE` | Add metrics from other tools (coverage, tests, security) to the health score |
| `--pattern "glob"` | Glob pattern to select files |
| `--no-gitignore` | Do not respect `.gitignore` (it is respected by default) |
| `--output "path"` | Directory to write reports to |
| `--silent` | Suppress console output (useful with file reporters and `--output`) |
| `--list` | List all supported formats and exit |
| `--no-tips` | Disable tips in output (skipped automatically when stdout is not a TTY or `CI` or `JSCPD_NO_TIPS` is set) |
| `--config "path"` | Path to .jscpd.json config file |

## Clone Kinds: Exact, Renamed, Similar

By default jscpd reports **exact** clones only: the token sequences are identical (whitespace, layout and, depending on the mode, comments do not count). Two opt-in families widen the net. This repo's config already turns on the first (renamed copies, `ignoreIdentifiers: consistent`), because its gate covers exact and renamed copies. Run them as separate passes after the default scan, because they find more and longer clones and change what a "clone" means.

**These passes are noisy by design.** An exact clone is almost always a real copy. A renamed or similar clone is a *candidate*: the flags deliberately ignore the very things (names, values, a statement or two) that often make two blocks different in meaning. Expect false positives from:

- boilerplate that is supposed to look alike: DTOs and models, config tables, enum-like maps, route or handler registrations, builders
- test files: `describe`/`it` blocks, fixtures and setup code repeat the same shape on purpose
- generated code, migrations, serializers, protocol bindings
- language idioms: two `reduce` loops or two `switch` statements that share structure but not logic
- small blocks: with `--ignore-identifiers` a 50-token block is mostly placeholders, so raise `--min-tokens`

Rules that keep the noise manageable:

- Run them **after** the exact clones are handled, one family at a time, so every hit is attributable to one flag.
- Start conservative: the config's identifiers alone (add `--ignore-literals` only when constants are the known problem), `--max-gap-lines 1` or `2` and `--similarity 0.85` or higher. Widen only when the tight run comes back empty. The repo's nightly and deep levels use the settings recorded as code_duplication/D-29.
- Treat every `[~…]` line, and a `(renamed)` line from `--ignore-literals`, as a lead to read, not a defect to fix. This repo gates exact and renamed copies through `python tools/dup.py gate` and reports near-miss copies only; use none of jscpd's own gating options.
- Never claim "N duplicates found" from a normalized run without saying which flags produced them.

### Type-2: renamed clones (`--ignore-identifiers`, `--ignore-literals`, `--ignore-annotations`)

Copies where someone renamed the variables or changed the constants:

```bash
python tools/dup.py jscpd -- --reporters ai <path>                         # the config's ignoreIdentifiers: function a(x) {…} matches function b(y) {…}
python tools/dup.py jscpd -- --reporters ai --ignore-literals <path>       # …and 10 matches 25, 'dev' matches 'prod'
python tools/dup.py jscpd -- --reporters ai --ignore-annotations <path>    # @Override / @Deprecated no longer split a clone
```

```
Clones:
basket.js:1-9 ~ cart.js:1-9 (renamed)
limits-dev.js:1-13 ~ limits-prod.js:1-13 (renamed)
---
```

- Keywords keep their meaning (`return` never matches `retry`), so structure still has to match.
- `--ignore-annotations` only acts in Java, Kotlin, Scala, Groovy, Python, Dart, Swift, JavaScript and TypeScript; in Ruby, Perl, T-SQL, Razor and CSS `@` means something else and is left alone.
- Positions in the report still point at the original source.
- Config keys: `ignoreIdentifiers`, `ignoreLiterals`, `ignoreAnnotations`.

### Type-3: near-miss clones (`--max-gap-lines`, `--similarity`)

Copies with a few edited lines, or functions rewritten with the same shape:

```bash
python tools/dup.py jscpd -- --reporters ai --max-gap-lines 2 <path>      # a copy with up to 2 inserted/changed lines becomes one clone
python tools/dup.py jscpd -- --reporters ai --similarity <path>           # functions whose normalized syntax trees share ≥82% of their subtrees
```

```
Clones:
save-account.js:1-12 ~ save-user.js:1-11 [~0.91 gap]
orders.ts:1-14 ~ refunds.ts:1-15 [~0.85 ast]
---
```

- `--max-gap-lines N` only joins clones the exact run already found, so it removes fragmentation rather than inventing matches; it works in every language. A merge is refused when the gap holds more tokens than the halves share (similarity would drop under `0.5`).
- `--similarity` normalizes the syntax tree of every function (local names and literals become markers, each name standing for one name on the other side; called names and operators stay) and scores the share of subtrees two trees have in common, so a renamed copy scores `1.0`, one inserted statement in a function of ten about `0.85`, a copy that calls other methods less. It applies to JavaScript, TypeScript, Python, Java, Kotlin, Scala, C#, Go, Rust, C, C++, PHP, Ruby, Swift and Clojure, and to their code blocks in Markdown and in Vue, Svelte and Astro files; other formats are a silent no-op. A function nested in another is part of it, and test files are left out. Start at the default `0.8` and lower to `0.7` only when looking for leads; read both functions before believing a low score.
- `similar` takes precedence over `renamed` when both apply (a merged clone is no longer identical even after normalization).
- Config keys: `maxGapLines`, `similarity`, `minNodes`.

### Where the kind shows up

- `console`: `Clone found (javascript, renamed)`, `Clone found (javascript, similar (gap) ~0.91)`, `Clone found (javascript, similar (ast) ~0.75)`.
- `json`: `"kind": "exact" | "renamed" | "similar"`, plus `"similarity"` and `"method": "gap" | "ast"` for similar clones, and the size of each normalized tree as `"nodes"` in `firstFile` and `secondFile` for ast ones.
- `sarif`: rules `jscpd/duplicate-code`, `jscpd/renamed-code`, `jscpd/similar-code` (clones merged across a gap), `jscpd/similar-function` (functions and classes paired by `--similarity`) and `jscpd/semantic-code` (`--semantic`); Code Climate uses the same `check_name` values.
- A default run reports only `exact` clones and its output is unchanged by these features.
- Normalized runs produce different clone fingerprints than exact runs. The repo's baseline, `tools/dup/baseline.yaml`, holds the gate's run with this config and is kept by `python tools/dup.py update` and `accept`; never point jscpd's `--baseline` at it.

## Codebase Summary (`--summary`)

`--summary` appends a refactoring-hotspot overview to the run output — use it to decide **where to refactor first** before diving into individual clones:

```bash
# Compact clone list + compact summary, optimized for agents
python tools/dup.py jscpd -- --reporters ai --summary --no-tips <path>

# Rank by complexity instead of tokens, top 5 lists
python tools/dup.py jscpd -- --reporters ai --summary --summary-by complexity --summary-top 5 <path>
```

With the `ai` reporter the summary is one line per entry:

```
Summary by tokens (321 files, 129 folders):
files (tokens/lines/size/cx/dup%):
src/files.ts 2052/363/11662/80/0.0%
long-line/theme-branded.js 498/15/2.5K/10/93.3%
...
folders (files/tokens/lines/size):
src/core 8/5264/843/27136
...
```

How to read it:
- **Top files** are ranked by the `--summary-by` metric, but every row carries all metrics — `tokens/lines/size/cx/dup%`.
- **cx** is a language-agnostic cyclomatic-complexity estimate from the token stream (1 + decision-point tokens like `if`/`while`/`&&`); treat it as a ranking signal, not an exact metric.
- **dup%** is the share of the file's lines covered by detected clones — a large file with high `dup%` is the best refactoring target. It reflects the clones of the current run, so with the Type-2/Type-3 flags it rises accordingly.
- **Folders** aggregate files into their direct parent directory (no cumulative ancestor totals).
- In `console` reporters the summary renders as aligned tables; in the `json` report it appears as an additive `summary` key (absent when the flag is off).

Config file equivalents: `"summary": true`, `"summaryTop": 10`, `"summaryBy": "tokens"`.

## Cross-Format Clone Detection

By default each format is compared only against itself. `--cross-formats` defines groups of related formats that share one comparison pool, so a block duplicated between a `.js` and a `.ts` file is reported as a clone:

```bash
# One group: compare JavaScript and TypeScript files together
python tools/dup.py jscpd -- --reporters ai --cross-formats "javascript,typescript" <path>

# Preset covering javascript, jsx, typescript, tsx
python tools/dup.py jscpd -- --reporters ai --cross-formats "js-ts" <path>

# Multiple groups are separated by ";"
python tools/dup.py jscpd -- --reporters ai --cross-formats "javascript,typescript;css,scss" <path>
```

Notes:
- When a group mixes TypeScript with JavaScript, TS files are compared with erasable type syntax stripped, so `function f(a: number): void` matches `function f(a)`. Reported positions still reference the original source.
- Groups need at least two formats; groups sharing a format are merged into one pool.
- In per-format statistics, a cross-format clone is attributed to one member format of the group.
- In config files the key is `crossFormats` (or `cross-formats`) and accepts a string (`"javascript,typescript;css,scss"`), an array of strings (`["javascript,typescript", "css,scss"]`), or an array of arrays (`[["javascript","typescript"],["css","scss"]]`).

## Comparing Two Codebases (`--compare`)

`--compare SOURCE TARGET` pairs the functions of two folders with the `--semantic` embedding model and lists which functions of each side have a counterpart in the other: the progress of a port to another language or framework, or the parity of two implementations of one app. It takes exactly two paths that do not overlap, needs the model once (`--semantic-download`), and runs no clone detection.

```bash
python tools/dup.py jscpd -- --compare python-lib/ rust-lib/ -r console                      # progress of a port and what is left
python tools/dup.py jscpd -- --compare ios/ android/ -r console-full                          # parity, with every pair and its similarity
python tools/dup.py jscpd -- --compare python-lib/ rust-lib/ -r json -o build/jscpd-compare --silent  # jscpd-compare.json for an agent
```

Functions pair by code first (each is the other's closest match), then by name when the names match once case and underscores are ignored and the code is similar enough. Every pair has its similarity and a level (`high`, `medium`, `low`) on the scale of the model, and the default report lists the pairs under other names on their own. jscpd measures tests and code in two blocks and pairs a test only with a test. `--min-tokens` defaults to 30 upstream (`tools/dup/jscpd.json` sets 50 here). Reporters: `console`, `console-full`, `json`, `markdown`. See the **[compare-codebases](../compare-codebases/SKILL.md)** skill for how the comparison works and how to check it, and **[code-migration](../code-migration/SKILL.md)** for porting code with it.

## Configuration File

The repo's settings are in `tools/dup/jscpd.json`, described in [tools/dup/README.md](../../../tools/dup/README.md); `python tools/dup.py jscpd --` passes it for you. Add no `.jscpd.json`. A change to `tools/dup/jscpd.json` changes the gate and its baseline, so ask the user first and refresh the baseline with `python tools/dup.py update` in the same PR.

## Refactoring Duplicated Code

Once you've detected clones, use the **dry-refactoring** skill for a guided workflow to eliminate them, with a strategy per clone kind:

→ **[dry-refactoring](../dry-refactoring/SKILL.md)** — step-by-step refactoring strategies and workflow for removing duplication.

## Improving Overall Codebase Health

For a broader "clean up this codebase" pass — duplication, then dead code, then the largest/most complex files, prioritized from `--health`/`--dashboard` and re-measured at the end — use **[codebase-refactoring](../codebase-refactoring/SKILL.md)**.
