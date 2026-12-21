# Engineering Handbook — Phase E2 plan

Decision logs, qualified IDs and the index. Roadmap:
[E2](roadmap.md#e2--decision-logs-qualified-ids-and-the-index-implementation).
Design §3, §7 and §10; decisions D-5, D-13, D-20 and D-23, and D-30 to D-32
(taken in this plan, 2026-12-21).

## Findings the plan rests on (main at ca029d2f)

- **Citations.** 744 bare `D-<n>` citations in 291 tracked files outside
  `plans/`, `vendor/` and `guide/` (the design counted 597 at dc859c5; it
  has grown), 93 distinct IDs. By area: firmware 334, tools 118, host 93,
  `docs/` 66, aux_controller 45, hwcaps 36, skills 24, protocol 17,
  fixture 7, `.github/` 3, `.codex/` 1. Most are in code and YAML comments
  (`.cpp`, `.hpp`, `.py`, `.yaml`, `.txt`, `.toml`, `.ld`, `.qml`, `.cmake`).
  Pattern used: `(?<![A-Za-z0-9_/-])D-\d+[a-z]?\b`.
- **Already qualified:** `multi_controller/D-169` (2), `imu_i2c/D-3` (1).
  Some prose names the log in words: `aux_controller D-20`
  (`tools/validation/config.py`), `code duplication X4, D-44`
  (`tools/tests/test_bench_fw.py`).
- **The logs.** Five numbered logs:

  | Log | Rows | Where |
  |---|---|---|
  | multi_controller | 178 (`D-0a`–`D-0c`, `D-1`–`D-175`) | deleted by `2ad3a407`; at `f0c5c8e3:plans/multi_controller/decisions.md` (277 lines) |
  | code_duplication | 49 | `plans/code_duplication/decisions.md` |
  | imu_i2c | 30 | `plans/imu_i2c/decisions.md` |
  | handbook | 29 | `plans/handbook/decisions.md` |
  | aux_controller | 22 | `plans/aux_controller/decisions.md` (older decisions are an unnumbered table in its `design.md` §2) |

  `plans/hil_automation/decisions.md` is prose without IDs. The deleted
  `esp32s3_images` and `workspace_portability` designs and the
  `5027f7a` `plans/archive/` hold no numbered decisions. So only
  multi_controller needs restoring.
- **Ambiguity.** 464 citations are unambiguous by ID (above 49, or
  `D-0a`–`D-0c`: multi_controller only). 280, in 104 files, match two to
  five logs: 147 all five, 87 code_duplication or multi_controller, 40
  four logs, 6 three. Examples: the jscpd and refactoring skills cite
  code_duplication D-12, D-17, D-22, D-29; `tools/agent_docs.yaml` cites
  handbook D-14 to D-28; `aux_controller/` cites aux D-11 to D-20 and
  multi_controller D-68 and D-167.
- **Generated outputs that carry citations:** `docs/protocol/*.md` and
  `protocol/include/.../gen/diag_codes.hpp` (from `protocol/defs/`),
  `docs/boards/*.md` (from `hwcaps/defs/`), and
  `guide/src/data/generated.json` (`tools/guide.py prepare`, which copies
  protocol text: D-154 and D-156 today).
- **The guide's human content** cites one bare ID in
  `guide/src/components/diagrams/` (counted with `git grep -c`, not read;
  D-28). It stays for `/guide` (roadmap E9 note).
- **Checks.** The `docs` check reads tracked Markdown with `plans/` and the
  skills (`reads_agent_files`); code trees are not its inputs.
  `test_agent_docs.RepoTest` runs the whole check on the tree inside `gen`,
  which every code change selects but a plans-only change does not.
  `tools/dup/baseline.yaml` records line positions, and its `reason`
  strings cite code_duplication IDs (D-37, D-39 ×44, D-46).
- **No formatter** (clang-format, ruff, flake8) checks line length.
- `tools/phases.py` reads `status.md` tables offline (`derive(...,
  offline=True)`), which the `initiatives` section uses.

## Decisions taken in this plan

- D-30: the bare-ID rule runs in `tools/agent_docs.py check` over every
  tracked text file outside `plans/`, `vendor/`, the guide's human content
  and the logs; the `docs` CI job runs it for Markdown and plans changes,
  `test_agent_docs.RepoTest` in `gen` for code. The `docs` check's inputs
  stay Markdown (E1).
- D-31: the index `docs/decisions/README.md` lists, for each decision, the
  files that cite it; a PR that adds or removes a citation regenerates it,
  and a stale index fails the `docs` check.
- D-32: the parser and generator are `tools/decisions.py`, a standalone
  module (like `tools/phases.py`) that `tools/agent_docs.py` and
  `tools/guide.py` import.

## Steps

1. **Restore the multi_controller log.** `docs/decisions/multi_controller.md`
   is `git show f0c5c8e3:plans/multi_controller/decisions.md` byte for byte
   under a short header: frozen, restored from `f0c5c8e3`, never edited,
   cited as `multi_controller/D-<n>`, the index is
   [README.md](../../docs/decisions/README.md). Its links are not checked
   (D-23, already in `tools/agent_docs.yaml`). `docs/README.md` gets a
   `docs/decisions/` folder entry.
2. **`tools/decisions.py`** (D-32).
   - Logs: `plans/*/decisions.md` (live) and `docs/decisions/*.md` except
     `README.md` (frozen). The initiative is the folder or file name. Rows
     are table rows whose first cell is `D-\d+[a-z]?`; a log without such
     rows (hil_automation) has none. Columns Id, Date, Area, Decision by
     header name.
   - Status: active, or superseded by a qualified ID when the row's text
     says "superseded by D-n" (partly superseded when it says "in part",
     "in the part" or "partly"); several supersessions are all kept.
   - Citations: qualified IDs `([a-z][a-z0-9_]*)/D-(\d+[a-z]?)` in tracked
     text files (git index, binary files skipped) outside the scan
     exclusions; the exclusions live in `tools/agent_docs.yaml` (one
     place, read by both tools). Cited-by lists files, not lines, so the
     index changes only when a file starts or stops citing.
   - Output `docs/decisions/README.md` (generated header naming the
     command): a short "how to cite" paragraph; then per initiative its
     log link, live or frozen, and a table Id (qualified), Date, Area,
     Decision (full text), Status, Cited by (relative links).
   - CLI: `python tools/decisions.py` writes; `--check` exits 1 when stale
     (through `genlib.driver.sync`). Functions for the other tools:
     `load_logs()`, `citations()`, `index_markdown()`,
     `site_decisions()`, `site_initiatives()`.
   - Tests `tools/tests/test_decisions.py`: fixture trees for row parsing
     (`D-0a`, missing columns, prose logs), supersession wording taken
     from real rows, citation scanning and exclusions, binary skip,
     stable output order, `--check` on a stale file.
3. **Inventory and rewrite.** A proposal script kept in the session's
   scratch space (not committed) assigns each occurrence:
   1. explicit wording on the line (`aux_controller D-20`,
      `code duplication ... D-44`, `multi-controller D-169`) → that log,
      and the redundant words go;
   2. an ID only one log has → that log;
   3. the file's area: `tools/dup*`, `tools/tests/dup`,
      `.github/workflows/dup.yml`, the jscpd, code-migration,
      codebase-refactoring, compare-codebases and dry-refactoring skills →
      code_duplication; `tools/agent_docs.*`, `docs/README.md` → handbook;
      the rest by step 4;
   4. otherwise compare the comment or sentence with each candidate row's
      text and pick the one it describes. An occurrence still in doubt
      is listed and asked of the user; never guessed.

   Rewrite every occurrence to `<initiative>/D-<n>` (each ID of a range
   or list qualified: `code_duplication/D-26 to code_duplication/D-28`).
   Keep the line structure; reflow a comment only where the line becomes
   much longer than its neighbours. Edit sources, never generated files,
   then run `python tools/gen/gen.py`, `python tools/hwcaps/gen.py`,
   `python tools/guide.py prepare` and `python tools/decisions.py`, and
   `python tools/dup.py update` if the `dup` check reports moved lines.
   Don't change a heading outside `plans/` without fixing the links to
   its anchor. Test files that need bare-ID fixtures build them at run
   time instead of holding them as text.
4. **The bare-ID rule** (D-20, D-30) in `tools/agent_docs.py check`:
   - a bare ID in a scanned file fails, with the file, line and the logs
     that have the ID;
   - a qualified ID whose initiative or row does not exist fails;
   - a stale `docs/decisions/README.md` fails, naming
     `python tools/decisions.py`;
   - the scan exclusions in `tools/agent_docs.yaml`: `plans/**`,
     `vendor/*/**`, `guide/src/content/**`,
     `guide/src/components/diagrams/**`, `guide/screenshots.json`,
     `docs/decisions/*.md`.
   The `docs` check's inputs add `tools/decisions.py` and
   `tools/tests/test_decisions.py`; `plan_docs` runs the new tests too.
   Tests in `tools/tests/test_agent_docs.py` (bare and qualified IDs,
   unknown initiative, unknown row, exclusions, stale index) and the
   selection tests in `tools/tests/validate_tests/` for the new inputs.
5. **Site data.** `tools/guide.py prepare` adds `decisions` (per log: its
   rows with qualified ID, date, area, text, status, superseded-by, cited
   by) and `initiatives` (per initiative from `tools/phases.py` offline:
   name, title, state, base, and each phase's id, scope, depends, D, I,
   state and PR links). Tests in `guide/tests/`. The `guide` check's
   inputs and the `docs.yml` paths add `tools/decisions.py`,
   `tools/phases.py` and `docs/decisions/`. The committed
   `generated.json` is regenerated.
6. **Docs and notes.**
   - `docs/agent-workflow.md`: outside `plans/` a decision is cited as
     `<initiative>/D-<n>`, and the PR regenerates the index; when an
     initiative finishes, its `decisions.md` moves to
     `docs/decisions/<initiative>.md` with the frozen header before the
     folder is deleted, and the index is regenerated.
   - `docs/development.md`: the `docs` row (bare IDs, the index) and the
     generator in the validation list.
   - `docs/README.md`: `tools/decisions.py`'s output and the restored log.
   - Roadmap notes: E5 (the `initiatives` and `decisions` sections and
     their shape; a plans-only change does not rebuild the site, so the
     work-in-progress data lags until the next guide build), E8 (the
     index and section to render).
7. **Review** (docs/agent-workflow.md, Review), fixes pushed.

Part 2, local Windows session (D-12):

- L1. `python tools/validate.py --only docs gen` and then
  `python tools/validate.py affected` on Windows; record the results in the
  PR and mark it ready.

## Gate

- `python tools/validate.py --only docs` (and `--only gen` after the
  rewrite) while iterating, `affected` before pushing.
- Changes under `tools/validation/` and `.github/` select every CI job in
  `amd64`; firmware and host builds run on the comment changes. No
  `ci:full`.
- The changed check runs once on Windows (L1); the PR stays a draft until
  then.
- No behaviour change, no bench.

## Exit criteria

- No bare decision ID in a scanned file; every qualified ID resolves to a
  row of the index.
- `docs/decisions/multi_controller.md` matches `f0c5c8e3` byte for byte
  below its header.
- `docs/decisions/README.md`, the `decisions` and `initiatives` sections
  are generated, with tests; a stale index fails the `docs` check.
- The PR records the inventory: counts per initiative and per assignment
  rule, and every occurrence decided by row text with its reason.
- `docs` and `gen` pass on Linux CI and on Windows (L1).

## Size

About 1800–2300 lines, excluding the restored log and the generated index:
the rewrite about 1500 (744 occurrences, mostly one line each), the tool
about 300, its tests about 250, the check and its tests about 150, site
data and tests about 100, docs about 60.
