# Code duplication — Design

[Roadmap](roadmap.md) · [Status](status.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

Copy-and-adapt has built up across the repo and nothing stops it growing.
This initiative adds duplication checks at three levels (X1a, X1b): a PR gate
that stops new copies, and scheduled runs that report the rest for you and
for agents. Reduction phases then remove the unnecessary copies one area at
a time, each shrinking the baseline the gate enforces. They are planned
after X1b, from a full report (D-16).

---

## 1. Where we start

A rough scan on `main` at `93c1a555` (2026-12-17), made with a throwaway
script rather than jscpd, so the numbers are only a guide:

- **Production code has exact and renamed copies**, not only tests:
  - the STM32 I2C, SPI and USART drivers
    (`firmware/platforms/stm32/{i2c_v2,spi_h7,usart}`) share their
    transfer and interrupt scaffolding;
  - `mod_motor`'s `pwm_dir.cpp` and `quadrature.cpp`, and
    `mod_servo/src/servo_pwm.cpp`, repeat the `openLocal` and logic shell;
    `mod_aux_link/src/aux_controller.cpp` mirrors
    `mod_motor/src/controller.cpp`;
  - the GUI backend's `connection_*.cpp`, `*_view.cpp` and
    `device_models.cpp`/`remote_model.cpp` mirror each other;
  - the ESP32-S3 and STM32H723 `app_descriptor.cpp` build the same bytes;
    the `hwcaps/boards/*` and `hwcaps/mcus/*` tables repeat their shape;
  - `tools/gen/gen.py` and `tools/hwcaps/gen.py` are one generator driver
    twice.
- **Tests repeat setup** heavily: the HIL fixture tests, the GUI tests, the
  firmware and aux native module tests, `tools/tests/validate_tests/`.
- **Nothing measures it**: no check in `tools/validate.py` or CI looks at
  duplication.

## 2. The tool (D-1)

[jscpd](https://github.com/kucherenko/jscpd) v5 (MIT) is a self-contained
Rust binary. Version 5.4.4 is pinned as the PyPI wheel in
`tools/requirements-dev.txt`, so Windows gets it with the other Python
tools. Linux takes its Python packages from Ubuntu, which has no jscpd and
refuses `pip install` outside a virtual environment, so a `dup` profile in
`tools/setup_linux.sh` runs `pipx install jscpd==5.4.4` (D-19). The wheel
installs `jscpd` and `cpd` executables (no `python -m jscpd`).
`tools/validation/workspace.py` finds the binary: `DRIVELINK_JSCPD`, then the
worktree or machine config, then PATH and Python's scripts folder.
`tools/doctor.py` reports a missing or wrong version. That work follows the
[drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).

Everything lives in `tools/dup/` and is driven by `tools/dup.py`:

| File | Holds |
|---|---|
| `tools/dup/jscpd.json` | The jscpd configuration (§3) |
| `tools/dup/baseline.yaml` | Every known copy, its files, keys, category and reason (§5) |
| `tools/dup/components.yaml` | Path prefixes → component names for the cross-component tags, and the isolated folder pairs with their reasons (§3) |
| `tools/dup/README.md` | The commands and file formats |

## 3. What is scanned and how (D-7, D-8, D-9, D-22)

- **Formats**: C, C++ and their headers, Python, TypeScript, JavaScript,
  Astro, and QML (`.qml` mapped to the `javascript` tokenizer, since jscpd
  has no QML format). Tests are scanned and gated like production code.
- **Excluded**: `vendor/`, `guide/vendor/`, every `node_modules/`, build
  output, and the generated outputs (`protocol/include/drivelink/protocol/gen/`,
  the hwcaps `gen/` folders, `host/data/planning.json`, the generated
  `docs/protocol/` pages). Generated code changes only through its generator.
- **Detection**: mode `weak` (whitespace and comments ignored);
  `ignoreIdentifiers: consistent` for renamed copies (a name must map to one
  name on the other side); minimum size 50 tokens and 5 lines (D-22, chosen
  in X1a over 30 and 80 tokens on this repo's counts). The report levels
  (D-29): similar functions at similarity 0.8 and 50 tokens or more, no gap
  merging, and semantic copies at 0.6 across languages and 0.825 within one.
- **Components**: `components.yaml` names the components, for example each
  `firmware/components/<name>`, `firmware/platforms/<name>`,
  `firmware/targets/<name>`, `host/<area>`, `protocol`, `aux_controller`,
  `fixture`, `hwcaps`, `tools`, `guide`. Every copy is tagged
  within-component or cross-component, and the reports list the
  cross-component ones first: they usually belong in `protocol/` or another
  shared library. Folder pairs that cannot share code are declared isolated
  in `components.yaml`, with a reason under §6, and `dup.py` passes them to
  jscpd as `skipIsolated`.

## 4. Levels (D-3)

| Level | Runs | Clone kinds | Effect |
|---|---|---|---|
| PR gate | Every PR whose changes touch scanned code (`validate.py --affected`), and locally | Exact, renamed | Fails on a new, grown or changed copy and on a stale baseline entry. A job summary |
| Nightly | `main`, `dup.yml` | Adds near-miss: similar functions (`similarity` 0.8, 50 tokens or more; D-29) | Reports only; lists expired temporary entries |
| Deep | Weekly on `main`, or dispatched by anyone | Adds semantic (the embedding model, cached in CI; 0.6 across languages, 0.825 within one, D-29) | Reports only, the trend over time, a priority score per group (D-30, D-31), and an update to the tracking issue |

`tools/dup.py gate | nightly | deep` runs a level locally with the same
settings as CI; `tools/dup.py update` and `accept` change the baseline
(§5). The baseline covers the gate's kinds only; the near-miss and semantic
copies of the other levels are reported, not gated.

## 5. The PR gate (D-18, D-20, D-23, D-62)

jscpd's own baseline stores only token fingerprints and counts, and no
report exposes them, so a reason can't be tied to its entries. `dup.py`
keeps its own baseline instead.

- **Groups**: jscpd reports a group of three or more copies as pairs that
  share one copy (§12). `dup.py` joins the pairs into groups: two places
  with the same file and lines are one place, and a pair joins its two
  places. A group of two copies is one pair.
- **Baseline**: `tools/dup/baseline.yaml`, one entry per known group:
  - its files, one per copy (forward-slash paths), without line numbers:
    with them every shifted line was a change, and 24 of 49 merges where
    both sides had changed the baseline conflicted in it;
  - the keys: jscpd's SARIF `jscpdCloneHash/v1` of each of its pairs (a
    hash of both copies' whole lines, independent of paths and of which
    copy comes first);
  - the kind and the largest pair's token count;
  - the category (§6) and the reason;
  - a measurement or explicit reasoning for per-MCU hot-path copies, and
    an issue and expiry condition for temporary ones.
- **Matching**: one jscpd run (JSON and SARIF reporters) on the change and
  one on the commit it starts from, which has every copy's lines:
  - a group with an entry of its own files, keys and tokens is known;
  - a copy the change left alone passes as out of date when it had no such
    entry on the base commit either (two merged PRs can cross); when it had
    one, the change took it out, and the gate fails until `update` puts it
    back;
  - any other group is traced place by place to the base's groups that the
    change touched, by where git's diff puts the old lines now (the same
    lines, or overlapping ones when it was edited) or by a shared key (it
    moved). Each place needs an old one of its own, and an old group counts
    only with two of its copies, so a known copy can't vouch for other code
    that lands on its lines;
  - a group with a place that comes from nowhere is new, also when it is
    one more copy of the same text and shares the entry's key; a group
    with more tokens than the base and its entry is grown: the gate fails;
  - a group with the same copies but another key or file is changed: the
    gate fails until `update` gives its entry the new ones, because after
    the merge nothing would link the entry to its copy;
  - an entry or place this change removed is stale: the gate fails, so a
    removed copy leaves the baseline in the same PR and can't come back
    unnoticed. One that matched nothing on the base commit already is only
    reported.
- **Commands**:
  - `tools/dup.py update` drops stale entries and rewrites changed and
    out-of-date ones (files, keys, tokens), keeping their category and
    reason. It touches no other entry, and leaves a group that joins
    entries with different reviewed reasons for `accept`;
  - `tools/dup.py accept` adds a new copy with its category, reason and
    the fields its category needs. Accepting duplication is therefore a
    visible baseline change that review sees. There are no inline
    `jscpd:ignore` markers.
- **First baseline**: X1a records today's copies with the category
  `existing` ("not yet reviewed"). `accept` refuses `existing`, so only the
  first baseline has it. A reduction phase either removes such a copy or
  gives it a real category. The summary shows how many remain.
- **CI**: the `dup` check is registered in `tools/validation/checks.py`
  with every scanned path, `tools/dup*` and the pin as inputs, so
  `--affected` selects it for any code change. Its own CI job installs the
  pin with `pip`, runs the check, uploads its reports as an artifact and
  writes the job summary (D-19).

## 6. Acceptable duplication (D-6)

X1a writes this policy into `docs/development.md`. A copy may stay, as a
baseline entry with its category, when it is one of these:

- **Per-MCU hot-path code**, where sharing it would break a measured
  performance, memory or build constraint, or where the entry states the
  reasoning explicitly. "Shared code is slower" is never assumed.
- **Test arrange blocks** that read better inline than behind a helper.
- **Coincidental likeness**: code that looks alike but changes for
  different reasons and would drift apart again.
- **Independent test or reference implementations**: a test oracle or
  reference model that must not share code with what it checks.
- **Hardware-mandated sequences**: register or bus sequences a datasheet or
  reference manual dictates.
- **Disproportionate cost**: sharing would add complexity out of
  proportion to the copy, or a resource overhead that is verified, or
  expected and substantial.
- **Temporary**: allowed only with a tracking issue and an expiry
  condition (a date or an event such as "when phase X merges"). The nightly
  run lists expired entries. The PR gate doesn't fail on dates, so a
  deadline passing never blocks unrelated PRs.

## 7. Reports (D-10, D-21)

Each level writes both reports under `build/dup/<level>/` locally and as
CI artifacts.

- **For agents**: `dup.py` renders compact `ai`-style lines
  (`path:lines ~ path:lines`, kind, tokens, state; no code) grouped by
  component, cross-component copies first. jscpd's own `ai` reporter knows
  neither components nor baseline categories. Alongside it,
  `dup-report.json` lists every copy with its kind, size, files, line
  ranges, component tags and baseline state (new, grown, known, out of
  date, with its category). Agents read the text first and query the JSON
  for details.
- **For the user**:
  - a Markdown job summary per run: copies and duplicated percentage per
    component, and the change against the baseline or the last run;
  - jscpd's HTML report with side-by-side fragments (nightly and deep);
  - the trend of the duplication percentage across recent `main` commits
    (`--history`, deep run);
  - the tracking issue (§8).

## 8. Scheduled runs (D-11, D-26, D-27, D-28)

`.github/workflows/dup.yml` runs on GitHub-hosted runners, separate from the
monthly full CI run and the bench's self-hosted nightly:

| Trigger | Levels | Issue |
|---|---|---|
| Nightly on `main` | nightly | rewrites its section |
| Weekly on `main` | deep | rewrites its section |
| `workflow_dispatch` (anyone, any branch) | the one chosen, deep by default | on `main` only; elsewhere printed |
| Pull requests changing `dup.yml`, `tools/dup.py`, `tools/dup/jscpd.json`, `tools/dup/components.yaml` or `tools/tests/dup/` | nightly and deep | printed (a dry run) |

GitHub dispatches only workflows already on `main`, so the pull-request
trigger is what tests a new or changed `dup.yml` before it merges (D-26).

- **Reports**: each level's files (§7) and jscpd's HTML report are an
  artifact, and `summary.md` is the job summary. No run uploads SARIF to
  code scanning (static_analysis/D-17).
- **The model** (D-28): the deep level needs the 548 MB embedding model.
  `tools/dup.py deep` downloads it when it is missing. CI caches
  `JSCPD_CACHE_DIR` (the model and the vectors jscpd keeps per project)
  keyed by the jscpd version: the model once per pin, the vectors after
  every deep run. Without saved vectors a deep run embeds every function,
  about 70 minutes on a hosted runner (§12), so the deep job's timeout is
  120 minutes; with them it takes seconds. The nightly job restores the
  vectors too, so GitHub never drops them as unused between weekly runs.
- **History**: the deep level checks out full history for `--history` and
  for the co-change counts (D-30). `git log -L` follows each copy's current
  lines back through history; a group's count is the commits that changed
  two or more of its copies, leaving out the commit that added each copy
  (copies added together don't count) and counting copies that overlap in
  one file as one. A shallow checkout gives no counts, and the reports say
  so.
- **The tracking issue** (D-27): one issue, found by a fixed label and
  created when missing. Its body has a section per level, each rewritten by
  that level's run on `main`:
  - nightly: near-miss copies per component, the top near-miss groups and
    the expired temporary entries;
  - deep: the highest priority groups with their scores and reasons
    (§11), semantic copies per component, the top cross-component copies
    of every kind and the trend.

  Body edits send no notification. A run adds a comment only when the
  gate's counts or the expired list changed since the body it replaces.
  `tools/dup.py` renders the issue text; the workflow posts it with `gh`.

## 9. Agents (D-12, D-13, D-24, D-25)

- **Finding jscpd**: `python tools/dup.py jscpd -- ARGS` runs the pinned
  jscpd (found as in §2) with `tools/dup/jscpd.json` unless ARGS give a
  config. Skills and docs use it instead of `npx jscpd` or a bare `jscpd`
  (D-25).
- **MCP**: `python tools/dup.py mcp` starts `jscpd --mcp` on the repo with
  that config, over stdio, looking for the gate's kinds (exact, renamed)
  unless a call names others. Its tools let an agent check a snippet, list
  a file's copies or compare two folders. Claude Code's `.mcp.json` runs it,
  and so does every other agent that reads a project-level MCP file; the
  others get a line in `docs/development.md` (D-25).
- **No pre-write rule**: nothing forces an agent to check before writing.
  During a task an agent acts on duplication only when CI flags it: a
  failing gate, or a finding on its own PR. `/review-pr` reports new and
  newly accepted copies from the `baseline.yaml` diff.
- **Skills** (D-24): all five jscpd skills (`jscpd`, `dry-refactoring`,
  `codebase-refactoring`, `compare-codebases`, `code-migration`) are copied
  from the jscpd 5.4.4 tag into `.claude/skills/`, with `.agents/skills/`
  stubs. Each is adapted: its commands go through `dup.py jscpd`, it is
  checked against the repo rules, and a skill that edits code adds the
  reduction rules (§11). A header names the source tag and the changes, and
  jscpd's MIT licence goes with them. They are updated with the jscpd pin.

## 10. Phase parts (D-15)

Every phase has a Part 1 and, when it needs the user's PC, a Part 2, both
recorded in its plan and PR (D-36 for the reduction phases):
- **Part 1** holds what a cloud Claude Code session can do: code, Linux
  checks, docs, CI workflow changes.
- **Part 2** holds what needs the user's PC: the one-time Windows run of
  a new or changed check, the Windows setup and doctor, trying the MCP
  server and skills in local agent sessions, and bench checks for firmware
  reductions.

A phase with a Part 2 keeps its PR a draft until Part 2 is done. A session
on the PC resumes the phase from the first unticked step.

## 11. Reductions (D-16, D-17)

After X1b merges, a deep run is dispatched on `main`. X2's planning starts
from that report and agrees the reduction phases with the user: areas,
order, which can run in parallel, and sizes (about 4000 changed lines each
at most). X2's plan commit writes them into the [roadmap](roadmap.md) and
[status](status.md).

- **Priority** (D-31): the deep level's score per copy group, highest
  first; ties go to cross-component groups, then the larger copy. A group
  scores for each signal it shows, and the reports list them as its
  reasons:

  | Signal | Detected by | Points |
  |---|---|---:|
  | Changed together | commits that changed two or more of its copies (`git log -L`, §8, D-30) | 1 each, up to 5 |
  | Drift | a near-miss copy at similarity 0.80 to 0.99: one copy likely got a fix the other didn't | 2, or 3 at 0.90 and above |
  | Repeated per board | copies under two or more `firmware/platforms/<p>/`, `firmware/targets/<t>/`, `aux_controller/targets/<t>/` or `.../backend/<b>/` folders (a platform and one of its own targets count as one): each new board adds one | 3 |
  | Must stay in sync | non-test copies on the device (`firmware/`, `aux_controller/`) and the host or `protocol/`, or in two languages | 3 |
  | Critical area | a copy under `critical` in `tools/dup/components.yaml` (the wire, boot and OTA, control loops) | 3 |
  | Copy count | copies past two (overlapping copies in one file count once) | 1 each, up to 3 |
  | Test gap | some non-test copies' files are included, imported, named (`test_<stem>` / `<stem>_test`), or paired via their own package header with a test, and others not | 2 |
  | Test code only | every copy is under `test/` or `tests/`, or named `test_*` or `*_test.*` | halved |

  The test gap is a proxy: a test that reaches a file through another
  header doesn't count, so it can flag a gap that isn't there.
- **Phases and ownership** (D-32, D-33): the phases X2 to X9b each own
  an area ([roadmap](roadmap.md)). A copy group belongs to the earliest
  phase among the areas of its non-test copies; a group of test copies only
  goes with a component's phase when every copy is in that component's own
  tests, else to X9a or X9b. A phase is done when no `existing` entry is
  left among the groups it owns, and acts on its reported groups scoring 5
  or more (D-34).
- **Each reduction phase**:
  - moves the shared part to the narrowest common home: a helper in the
    component, a shared component, `protocol/`, or a test support library;
  - moves every caller in the same PR and deletes the copies (no shims);
  - keeps behaviour: no change to the wire, a safety rule, hot-path timing
    or board memory without the user's approval;
  - shrinks the baseline in the same PR, and gives any
    `existing` entry it keeps a real category.

X3 shares setup and pure logic in firmware components. The local and aux
controllers keep their own live control and output paths. X4 owns the
reset-line adapter group across the native, ESP32-S3 and STM32 backends
(D-37). X4 takes every module adapter group, branches on aux 9c (#331),
and keeps one `PeriodicTask` tick loop per backend while sharing its
lifecycle (D-45 to D-49). Known baseline groups can be classified through
their category metadata. `dup.py` manages their keys, locations and
membership (D-38).

X5 covers the F411 images as well as the H723, since both build the STM32
platform, and takes the I2C master and aux link decoder groups that appeared
after their areas' phases merged (D-51, D-52). X9b takes the test-only groups
X7 missed (D-53). X8 and X9b don't wait for HIL D and E (D-50).

X6 owns `host/gui/` with its tests (D-33, D-39). It shares the GUI's
list-model plumbing and subscription-slot lifecycle with every GUI rule
unchanged, and a pixel diff of the scenario screenshots shows the GUI
looks the same (D-40).

X7 edits the guide's components itself, and their rendered HTML stays
identical (D-41). The two generators share `tools/genlib/` (D-42). X7 may
change hwcaps C++, which every firmware compiles, if it records the image
sizes and runs the layout cases on the bench (D-43). An owned group whose
lines an open PR of another initiative is changing goes to a later phase
that waits for that PR. X7 sends its `tools/bench_fw.py` groups to X4 this
way (D-44).

## 12. Facts

From jscpd's repository (README, `FORMATS.md`, `docs/rust.md`,
`docs/ai-ready.md`, `docs/ci-and-hooks.md`, `docs/monorepos.md`, the
releases page), read on 2026-12-18:

- v5.4.4 is the latest release (2026-12-17). It is published on npm, on
  PyPI (platform wheels) and as release binaries for macOS, Linux (glibc and
  musl) and Windows, each on x64 and arm64. It needs no Node at runtime.
- **Clone kinds**: `exact` by default; `renamed` with `ignoreIdentifiers`
  (`consistent` or `blind`) and `ignoreLiterals`; `similar` from
  `maxGapLines` (gapped copies; default 0, which is off) and `similarity`
  (syntax-tree subtrees, Jaccard, default ratio 0.8); `semantic` from
  `--semantic`, experimental, with a 548 MB embedding model fetched by
  `--semantic-download`. `--kind` filters the reported kinds.
- **Baseline**: version 2 fingerprints are a hash of the copy's code
  tokens, with no paths and no line numbers; moving, renaming or
  re-indenting a file keeps a copy known.
  - `--update-baseline` writes the file.
  - `--fail-on-new-clones [N]` fails on new copies, independent of
    `--threshold`.
  - `--baseline-from-ref` compares with a git ref instead of a file.
- **Reporters**: console, json, xml, csv, html, markdown, badge, sarif,
  codeclimate, openmetrics, `ai`, xcode, threshold, silent. `--history`
  charts duplication over `--first-parent` commits and needs full history.
  `--summary` lists the top files and folders.
- **Agents**: `--mcp` runs an MCP server over stdio with the tools
  `check_duplication`, `get_file_clones`, `get_statistics`,
  `check_current_directory` and `compare_folders`. Five agent skills are
  published in the repository. `--lsp` serves editors.
- **Isolation and exit codes**: `skipIsolated` takes folder groups;
  `--fail-on-empty` makes an empty scan fail. Exit code 0 means no gate
  fired, 1 means a gate fired or there was an error, and 2 means a bad
  command line.
- **No QML format**: `--formats-exts "javascript:qml"` maps the extension.

From jscpd's source (`rust/crates/cpd-reporter/src/baseline.rs`,
`json_reporter.rs`, `sarif.rs`, `shared.rs`, `codeclimate.rs`,
`rust/crates/cpd/src/options.rs`, `cli.rs`, `main.rs`,
`rust/scripts/build-pypi-wheels.py`) and PyPI, read on 2026-12-18:

- **Baseline file**: `{"version": 2, "fingerprints": {"<16 hex>": count}}`,
  with no paths, kinds or lines. `--update-baseline` rewrites it from the
  current scan and prints how many fingerprints were added and removed. It
  lists no stale entries.
- **No report exposes the version 2 fingerprint.** The JSON report's
  duplicates hold `format`, `lines`, `fragment` (copy A's text), `tokens`,
  `firstFile`/`secondFile` (`name`, `start`, `end`, `startLoc`, `endLoc`),
  `isNew`, `kind`, and `similarity`/`method` for near-miss copies. Its
  `statistics` block carries `total` and per-`formats` counts.
- **SARIF** gives each copy `partialFingerprints["jscpdCloneHash/v1"]`
  (also `properties.clone_hash`): a 16-hex hash of both copies' whole
  lines, independent of their order. Copy A is the result's location and
  copy B its `relatedLocations[0]`. This is the key `dup.py` uses (D-18,
  D-23).
  The codeclimate fingerprint mixes that hash with a path and line, so it
  isn't stable.
- **Config file**: camelCase keys, unknown keys not rejected. `skipIsolated`
  (folder groups), `formatsExts` (the CLI string syntax),
  `ignoreIdentifiers` (`true`/`"consistent"`/`"blind"`), `maxGapLines`,
  `similarity`, `kind`, `history`, `reporters`, `output`, `ignore`,
  `failOnNewClones` and `minTokens`/`minLines` are all accepted.
- **Gate kinds**: `--fail-on-new-clones` counts the clones the run keeps,
  which `--kind` filters (inferred from `main.rs`; the filter itself is in
  `cpd-finder`).
- **PyPI**: 5.4.4 has wheels for Windows x64 and arm64, Linux x64 and
  arm64 (manylinux 2.17 and 2.34, musllinux 1.2) and macOS. The wheel
  installs the `jscpd` and `cpd` executables and no Python package.

**Settled in X1a** (jscpd 5.4.4 from PyPI on Linux x64, run on `main` at
`3a69632` with a draft config: §3's formats and exclusions, `mode: weak`,
`ignoreIdentifiers: consistent`, 50 tokens and 5 lines; and on a scratch
tree of three copies of one function, 2026-12-17):
- **Renamed copies get a key.** Every SARIF result has
  `jscpdCloneHash/v1`, for `jscpd/duplicate-code` (exact) and
  `jscpd/renamed-code` alike: 1457 results on the repo (227 exact, 1230
  renamed), each with a key; 1450 distinct keys, so a few copy pairs share
  one.
- **The key changes with any whitespace or comment edit inside a copy**,
  even though the copy is still found with the same token count:
  re-indenting a line, changing a comment's text, deleting a comment, and
  adding a blank or comment line each gave a new key. Restoring the text
  gave the old key back. Moving a copy down the file (lines added above it)
  and renaming its file kept the key. Two runs give byte-identical SARIF.
  The gate's "changed" rule (§5) is what ties these edits to their entry.
- **jscpd reports a group of three or more copies as pairs that share one
  copy** (the first it finds), not as every pair: copies A, B and C give
  A–B and A–C. Deleting or renaming A makes jscpd report B–C instead, a
  pair with a key and file pair the baseline has never seen. On the repo,
  133 copies are the shared side of more than one pair (up to 27 pairs).
- **`.qml` maps from the config file**: `"formatsExts":
  "javascript:js,mjs,cjs,qml;..."` raises the JavaScript sources from 4 to
  72 files. QML gives 34 copies (29 renamed, 5 exact), mostly real repeats
  in `host/gui/app/` (plot panels in `TunePage.qml`, a checkbox style in
  `AgentTab.qml` and `OtaDialog.qml`, popovers in `Shell.qml`); the
  smallest are runs of property bindings. Not noisy.
- **Astro** files are split: the frontmatter counts as `astro` and the
  markup as `html` (19 files each); the 22 Astro copies are in the markup.
- **Generated outputs outside `gen/` folders**: `hwcaps/boards/*.cpp`,
  `hwcaps/mcus/*.cpp` (from `tools/hwcaps/gen.py`) and
  `host/gui/theme/Theme.qml` (from `gen_theme.py`) carry a "do not edit"
  header and are excluded with the other generated outputs (§3, D-7).
  `firmware/test/native/third_party/` (doctest) is vendored and excluded.
- **Run time**: the whole repo (1043 files, 2.0 million tokens) scans in
  under a second (0.6 s reported, 0.9 s wall, 4 cores).
- **Minimum size**: 50 tokens and 5 lines (D-22). Pairs at 30, 50 and 80
  tokens: 4369, 1457 and 403 (14.5%, 5.8% and 2.1% of lines duplicated).

**Read while planning X1b** (jscpd's repository at the 5.4.4 tag,
`skills/`, `docs/ai-ready.md`,
`rust/crates/cpd-semantic/src/embed/cache.rs`, 2026-12-18):
- Each skill is one `skills/<name>/SKILL.md` (115 to 276 lines). They call
  `npx jscpd` with jscpd's defaults. `codebase-refactoring` also uses
  `--health` and `--dead-code`; `compare-codebases` and `code-migration`
  use `--compare` and the embedding model. The repository's licence is MIT
  (`LICENSE` at its root).
- jscpd keeps the model and its per-project vectors in `$JSCPD_CACHE_DIR`,
  else the platform cache folder (`%LOCALAPPDATA%\jscpd\cache`,
  `$XDG_CACHE_HOME/jscpd` or `~/.cache/jscpd`).
- `jscpd --mcp PATHS` scans in the background as it starts; detection
  options apply to the scan and to snippet checks, and `--kind` sets the
  kinds a call gets when it names none. The server never downloads the
  model; without it a semantic request reports `semantic` as unavailable.
- The near-miss `ast` method leaves test files out.

**Settled in X1b** (jscpd 5.4.4 from PyPI; locally on Linux x64 with 4
cores and 15 GB, and on a GitHub `ubuntu-latest` runner with 4 cores, PR
#310's first workflow run, 2026-12-18):
- **Run time and memory.** Locally the gate takes 2.6 s (425 MB peak) and
  the nightly level 4.6 s with its own gate pass. On the runner the model
  download takes 4.5 s (523 MB on disk). A deep run with no saved vectors
  embeds 6203 functions on the CPU: 68 min 43 s wall, about 2 cores busy,
  1.5 GB peak. The same run with the vectors saved takes 5.3 s (541 MB),
  and a semantic-only scan 2.7 s. The vectors take 19 MB. So the deep job
  caches the model and the vectors, and its timeout covers a run without
  them (120 min, §8).
- **Near-miss copies** have kind `similar`, `method` `gap` or `ast` and a
  `similarity` in the JSON report; SARIF names them `jscpd/similar-code`
  (gap) and `jscpd/similar-function` (ast), with `jscpdCloneHash/v1` as for
  the gate kinds. Semantic copies have kind `semantic` and a `similarity`;
  `--semantic-threshold` (default 0.4125) applies across languages and
  `--semantic-same-threshold` (default 0.6375, or the first plus 0.225)
  within one, and `--semantic-scope` takes `all`, `same` or `cross`.
- **Gap merging changes the gate kinds.** With `maxGapLines`, jscpd merges
  neighbouring exact and renamed copies into one `similar` copy, so a
  nightly or deep run that reads the gate kinds from its own scan saw 1136
  groups and 137 stale entries where the gate sees 1263 and none. The
  nightly and deep levels therefore read the gate kinds from a gate pass of
  their own, then run the level's presets for the reported kinds.
- **`--history`** adds a `history` list (commit, date, subject, clones,
  percentage, per point) to the JSON report, a chart to the HTML report
  and a table to the console. It writes no other file and needs full
  history; 5 commits took 7.3 s and 836 MB.
- **Co-change counts** (D-30): `git log -L` over each of the 2,822 copies
  of 1,504 groups (gate, near-miss and semantic, 1,378 commits) took 38 s
  with 4 processes in parallel. Leaving out each copy's first commit, 219
  groups have a commit that changed two or more copies; the most is 8.
- **Priority score** (D-31): the proposal's run over the same 1,504 groups
  gave 7 scoring 8 or more, 64 scoring 5 to 7 and 431 scoring 1 to 4, with
  749 of test code only. Scoring takes under a second after the counts.
- **`jscpd --mcp` reads `--config` and `--kind`**, and answers MCP's
  `initialize` and `tools/list` over stdio with the five tools above.
- **Project MCP files**: Claude Code reads `.mcp.json`, Codex
  `.codex/config.toml` (`[mcp_servers.<name>]`, only in a trusted project)
  and Antigravity `.agents/plugins/<name>/mcp_config.json` (`mcpServers`,
  paired with `plugin.json`; a loose `.agents/mcp_config.json` is ignored).
- **`--ignore` on the command line replaces the config's whole ignore
  list**, so a passthrough command that sets it scans vendored and
  generated code again.
- **Windows run (Part 2, 16 logical CPUs, 31.3 GB RAM, 2026-12-18):**
  `nightly` takes 4.6 s; `deep` with an empty `%LOCALAPPDATA%\jscpd\cache`
  downloads the model and finishes in 34 min 47 s (about half the 4-core
  runner's 69 min embedding time); a warm `deep` run takes 159.7 s total
  (`gate` 0.9 s, warm semantic scan 2.0 s, `--history-limit=30` 109.9 s,
  co-change counts 37.6 s, scoring 0.6 s), with exact count parity against
  Linux (1263 gate, 42 near-miss, 195 semantic). Upstream jscpd 5.4.4's
  `--summary` prints `0.0%` in the per-file `dup%` column on Windows
  (WSL/Linux prints real shares); `tools/dup.py`'s `summary.md` computes
  per-component shares from normalized paths and matches Linux identically.

**Checked while planning X2** (2026-12-18):
- **The first deep run on `main`** (run 50289610627 on `01d386d`,
  dispatched, no saved vectors) created the tracking issue
  [#315](https://github.com/drivelinkorg/drivelink_v2/issues/315) with the
  `duplication-report` label and the deep section (priorities, semantic
  copies per component, the largest cross-component copies and a 31-commit
  trend), as §8 describes. It found 1,263 gate groups (all `existing`,
  7.8% of 231,993 scanned lines), 42 near-miss and 195 semantic groups.
- **The trend fails on Windows.** jscpd's `--history` checks out older
  commits, and Windows refuses `guide/src/content/docs/concepts/aux.mdx`
  (`AUX` is a reserved device name; renamed in `67c5b017`), so `dup.py
  deep` on Windows printed the error and wrote reports without a trend,
  with nothing in the summary. X2 makes the summary say why.
