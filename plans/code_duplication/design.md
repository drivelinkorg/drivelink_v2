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
tools. Linux takes its Python packages from Ubuntu, which has no jscpd, so
X1a adds an install step to `tools/setup_linux.sh` and the CI images. That
work follows the
[drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md),
and `tools/doctor.py` reports a missing or wrong version.

Everything lives in `tools/dup/` and is driven by `tools/dup.py`:

| File | Holds |
|---|---|
| `tools/dup/jscpd.json` | The jscpd configuration (§3) |
| `tools/dup/baseline.json` | jscpd's baseline: one content fingerprint per known copy |
| `tools/dup/accepted.yaml` | The accepted copies and isolated folder pairs, each with a reason (§5, §6) |
| `tools/dup/components.yaml` | Path prefixes → component names, for the cross-component tags (§3) |

## 3. What is scanned and how (D-7, D-8, D-9)

- **Formats**: C, C++ and their headers, Python, TypeScript, JavaScript,
  Astro, and QML (`.qml` mapped to the `javascript` tokenizer, since jscpd
  has no QML format). Tests are scanned and gated like production code.
- **Excluded**: `vendor/`, `guide/vendor/`, every `node_modules/`, build
  output, and the generated outputs (`protocol/include/drivelink/protocol/gen/`,
  the hwcaps `gen/` folders, `host/data/planning.json`, the generated
  `docs/protocol/` pages). Generated code changes only through its generator.
- **Detection**: mode `weak` (whitespace and comments ignored);
  `ignoreIdentifiers: consistent` for renamed copies (a name must map to one
  name on the other side); minimum size starting at 50 tokens and 5 lines.
  X1a compares a few sizes on this repo and records the one it picks as a
  decision with the counts.
- **Components**: `components.yaml` names the components, for example each
  `firmware/components/<name>`, `firmware/platforms/<name>`,
  `firmware/targets/<name>`, `host/<area>`, `protocol`, `aux_controller`,
  `fixture`, `hwcaps`, `tools`, `guide`. Every copy is tagged
  within-component or cross-component, and the reports list the
  cross-component ones first: they usually belong in `protocol/` or another
  shared library. Folder pairs that cannot share code are declared isolated
  in `accepted.yaml`, with a reason under §6, and `dup.py` passes them to
  jscpd as `skipIsolated`.

## 4. Levels (D-3)

| Level | Runs | Clone kinds | Effect |
|---|---|---|---|
| PR gate | Every PR whose changes touch scanned code (`validate.py --affected`), and locally | Exact, renamed | Fails on new copies and on a mismatch between the baseline and `accepted.yaml`. SARIF annotations and a job summary |
| Nightly | `main`, `dup.yml` | Adds near-miss: gapped copies (`maxGapLines`) and similar functions (`similarity`) | Reports only; lists expired temporary entries |
| Deep | Weekly on `main`, or dispatched by anyone | Adds semantic (the embedding model, cached in CI) | Reports only, the trend over time, and an update to the tracking issue |

`tools/dup.py gate | nightly | deep` runs a level locally with the same
settings as CI, and `tools/dup.py update` refreshes the baseline (§5).

## 5. The PR gate (D-4, D-5)

- **Baseline**: jscpd's own. Each copy is fingerprinted by its tokens, not
  its line numbers, so moving or re-indenting code keeps it known, and a
  change inside a copy makes it new. The gate runs with
  `--baseline tools/dup/baseline.json --fail-on-new-clones`.
- **Stale entries fail**: the gate fails when a baseline entry no longer
  matches any copy, and prints the `tools/dup.py update` command. A removed
  copy therefore leaves the baseline in the same PR and can't come back
  unnoticed.
- **Accepted copies**: every baseline entry needs an entry in
  `accepted.yaml`, and every entry needs a copy. Each entry holds the files,
  the category (§6), the reason, and the measurement or tracking issue its
  category needs. `update` adds new copies to the baseline only when they
  have entries, so accepting a copy is a visible change to two files that
  review sees. There are no inline `jscpd:ignore` markers.
- **First baseline**: X1a records today's copies. Their entries get the
  category `existing` ("not yet reviewed"), which only the first baseline
  may use. A reduction phase either removes such a copy or gives it a real
  category.
- **CI**: the `dup` check is registered in `tools/validation/checks.py`
  with every scanned path, `tools/dup*` and the pinned version as inputs,
  so `--affected` selects it for any code change. The CI job uploads the
  SARIF to GitHub code scanning and writes the job summary.

## 6. Acceptable duplication (D-6)

X1a writes this policy into `docs/development.md`. A copy may stay, with
an `accepted.yaml` entry, when it is one of these:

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

## 7. Reports (D-10)

Each level writes both reports under `build/dup/<level>/` locally and as
CI artifacts.

- **For agents**: jscpd's `ai` text (paths and line ranges, no code),
  grouped by component with cross-component copies first. Alongside it,
  `dup-report.json` lists every copy with its kind, size, files, line
  ranges, component tags and baseline state (new, known, accepted
  category). Agents read the text first and query the JSON for details.
- **For the user**:
  - SARIF annotations on the PR diff (GitHub code scanning; the repo is
    public, so it is free);
  - a Markdown job summary per run: copies and duplicated percentage per
    component, and the change against the baseline or the last run;
  - jscpd's HTML report with side-by-side fragments (nightly and deep);
  - the trend of the duplication percentage across recent `main` commits
    (`--history`, deep run);
  - the tracking issue (§8).

## 8. Scheduled runs (D-11)

`.github/workflows/dup.yml` runs on GitHub-hosted runners: nightly and
weekly on `main`, plus `workflow_dispatch` for anyone wanting a deep run
now. It is separate from the monthly full CI run and the bench's
self-hosted nightly. The deep run needs full git history for `--history`
and caches the embedding model. Deep runs on `main` update one tracking
issue with the human report: the summary table, the trend, the top
cross-component copies and the expired temporary entries. A run on a
branch only prints what it would post.

## 9. Agents (D-12, D-13)

- **MCP**: the jscpd MCP server (`jscpd --mcp <repo>`, over stdio) is
  added to the repo's agent MCP configs (Claude Code's `.mcp.json`, and the
  Codex and Antigravity equivalents where they exist). Its tools let an
  agent check a snippet, list a file's copies or compare two folders.
- **No pre-write rule**: nothing forces an agent to check before writing.
  During a task an agent acts on duplication only when CI flags it: a
  failing gate, or a finding on its own PR. `/review-pr` reports new and
  newly accepted copies.
- **Skills**: jscpd's published agent skills (`jscpd`, `dry-refactoring`,
  `codebase-refactoring`, `compare-codebases`, `code-migration`) are copied
  from the jscpd 5.4.4 tag into `.claude/skills/`, with `.agents/skills/`
  stubs. They are reviewed once against the repo rules; a skill that
  conflicts is adapted, or dropped with the user's approval. They are
  updated together with the jscpd pin.

## 10. Phase parts (D-15)

Every phase has two parts, both recorded in its plan and PR:
- **Part 1** holds what a cloud Claude Code session can do: code, Linux
  checks, docs, CI workflow changes.
- **Part 2** holds what needs the user's PC: the one-time Windows run of
  a new or changed check, the Windows setup and doctor, trying the MCP
  server and skills in local agent sessions, and bench checks for firmware
  reductions.

The PR stays a draft until Part 2 is done. A session on the PC resumes the
phase from the first unticked step.

## 11. Reductions (D-16, D-17)

After X1b merges, a deep run is dispatched on `main`. X2's planning starts
from that report and agrees the reduction phases with the user: areas,
order, which can run in parallel, and sizes (about 4000 changed lines each
at most). X2's plan commit writes them into the [roadmap](roadmap.md) and
[status](status.md).

- **Priority**: cross-component copies first, then the largest groups,
  production before tests on a tie.
- **Each reduction phase**:
  - moves the shared part to the narrowest common home: a helper in the
    component, a shared component, `protocol/`, or a test support library;
  - moves every caller in the same PR and deletes the copies (no shims);
  - keeps behaviour: no change to the wire, a safety rule, hot-path timing
    or board memory without the user's approval;
  - shrinks the baseline and `accepted.yaml` in the same PR, and gives any
    `existing` entry it keeps a real category.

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

**Open, for X1a** (a run on this repo; recorded here with the result):
- the JSON report's exact schema;
- the baseline file's schema, and how `dup.py` ties each `accepted.yaml`
  entry to its fingerprint and spots stale entries;
- whether the extension mapping and `skipIsolated` work from the config
  file or only on the command line;
- that the PyPI wheels install on Windows x64 and on Linux x64 and arm64
  (pushes to `main` run both architectures);
- the minimum size;
- the gate's run time on the whole repo;
- the noise level of QML scanned as JavaScript.

**Open, for X1b**:
- the run time and memory of the nightly and deep levels on a hosted
  runner;
- how the embedding model is cached;
- the exact files and licence notices of the vendored skills;
- which MCP config files Codex and Antigravity read.
