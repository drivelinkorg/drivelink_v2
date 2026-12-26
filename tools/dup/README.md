# Duplication gate (`tools/dup.py`)

[jscpd](https://github.com/kucherenko/jscpd) 5.4.4 finds copied code;
`tools/dup.py` joins its findings into copy groups, tags them with
components and compares them with the baseline in this folder. The design
is in [plans/code_duplication/design.md](../../plans/code_duplication/design.md)
(§2 to §9); the decisions are code_duplication/D-1 to code_duplication/D-31 in its `decisions.md`.

## Commands

```text
python tools/dup.py gate                    # what CI runs: exit 1 on a new, grown or stale copy
python tools/dup.py nightly                 # adds near-miss copies; reports only
python tools/dup.py deep                    # adds semantic copies, priority scores and the trend; reports only
python tools/dup.py update                  # refresh the baseline after a move, rename or removal
python tools/dup.py update --init           # record today's copies (only when there is no baseline)
python tools/dup.py accept FILE:LINE --category CATEGORY --reason "why" [--measurement TEXT]
                                            [--issue URL --expires WHEN]
python tools/dup.py issue LEVEL --current FILE [--run-url URL]
                                            # the tracking issue's body from a nightly or deep run
python tools/dup.py mcp                     # jscpd's MCP server on the repo, over stdio (.mcp.json)
python tools/dup.py jscpd -- ARGS           # the pinned jscpd with jscpd.json unless ARGS give --config
python tools/validate.py --only dup         # the tests, then the gate
```

`--jscpd PATH` names the jscpd program; otherwise `DRIVELINK_JSCPD`, the
`dup.jscpd` machine or worktree setting, PATH and Python's scripts folder
are tried in that order (`python tools/doctor.py --for quick` checks it).
Install it with `python -m pip install -r tools/requirements-dev.txt`
(Windows) or `sudo sh tools/setup_linux.sh dup` (Linux).

Each level writes under `build/dup/<level>/`:

| File | Holds |
|---|---|
| `dup-report.txt` | One line per copy group, grouped by component, cross-component groups first, with state and category: read this first |
| `dup-report.json` | Every group: kind, tokens, places (file, lines, component), components, cross-component flag, state and category (near-miss and semantic groups add similarity and method), the stale baseline entries and the gate's counts; nightly and deep add the reported counts and expired entries, deep each group's co-change count (`cochanges`), priority `score` and `reasons`, and the trend |
| `summary.md` | Per component: groups, duplicated lines, `existing` entries, and the change against the baseline; nightly and deep add near-miss and semantic groups per component, deep the highest priority groups and the trend (the CI job summary) |
| `jscpd-report.json`, `jscpd-report.sarif` | jscpd's own reports of the level's run; `dup.py` reads each copy's key from the SARIF |
| `jscpd-gate.json`, `jscpd-gate.sarif` | Nightly and deep: jscpd's reports of the gate's settings, where the baseline state comes from (the near-miss run merges some exact and renamed copies into bigger similar ones) |
| `html/index.html` | Nightly and deep: jscpd's HTML report |
| `jscpd-history.json` | Deep: the gate's settings over the last 30 commits (`--history`), the trend in the reports; missing without git history |
| `jscpd-history.reason.txt` | Deep: why the `--history` pass failed (jscpd's exit code and git's `error:` line, or the last line); the reports and the tracking issue then say `Trend: none (<reason>)` |
| `issue-body.md`, `issue-comment.md` | Written by `issue`: the tracking issue's new body, and a comment only when the gate's counts or the expired entries changed (design §8) |

## Files

| File | Holds |
|---|---|
| `jscpd.json` | jscpd's settings: formats (`.qml` read as JavaScript), mode `weak`, `ignoreIdentifiers: consistent`, 50 tokens and 5 lines (code_duplication/D-22), the ignored vendored and generated code and this tool's test data |
| `components.yaml` | Path prefixes and their component names, the isolated folder pairs with their reasons (passed to jscpd as `skipIsolated`), and the `critical` path prefixes used by the deep level's priority score (code_duplication/D-31) |
| `baseline.yaml` | Every known copy group, its category and reason |

The tests are in `tools/tests/dup/`. The report tests compare with golden
files in `tools/tests/dup/data/basic/golden/`; after a deliberate change to a
report, run `DUP_REGENERATE=1 python tools/tests/dup/test_reports.py` and
review the diff.

## How the gate matches

jscpd reports a group of three or more copies as pairs that share one copy,
so `dup.py` joins pairs into groups: places with the same file and lines are
one place (a block that repeats within its own lines makes no group). The gate covers exact and renamed copies; for each group, place
by place:

- a place is known when it overlaps an entry place in the same file, or when
  one of its pairs has a key the entry holds (the copy moved, or its file was
  renamed);
- all places known and no more tokens than recorded: **known**, or **out of
  date** when a place or key changed (it passes; `update` refreshes it);
- more tokens than recorded: **grown** (fails);
- a place the entry doesn't hold, or a group with no entry: **new** (fails);
- an entry place nothing matches, or an entry with no group: **stale**
  (fails; `update` drops it).

A failure prints each place as `file:lines` and the command that fixes it:
remove the copy, `accept` it with a category, or `update` for a stale entry.

## Baseline format

```yaml
version: 1
groups:
  - kind: renamed                  # exact | renamed
    tokens: 118                    # the largest pair's
    places:
      - {file: firmware/components/mod_motor/src/pwm_dir.cpp, lines: [20, 33]}
      - {file: firmware/components/mod_motor/src/quadrature.cpp, lines: [19, 41]}
    keys:                          # SARIF partialFingerprints["jscpdCloneHash/v1"]
      - {key: "0f3a9c41d2b7e865", places: [0, 1]}
    category: existing
    reason: ""
```

Paths are repo-relative with forward slashes. Places are sorted by file and
lines, keys by key, and groups by their first place. `dup.py` writes the
file; edit only a group's category and its fields, or use `accept`.

## Categories and their fields

When each category applies is in
[development.md](../../docs/development.md#duplication-gate-toolsduppy) (design
§6). What `dup.py` requires:

| Category | Needs |
|---|---|
| `existing` | Nothing: recorded by `update --init`, not yet reviewed. `accept` refuses it |
| `per-mcu-hot-path` | `reason`, and `measurement`: the measured constraint, or the explicit reasoning |
| `test-arrange` | `reason` |
| `coincidental` | `reason` |
| `independent-implementation` | `reason` |
| `hardware-sequence` | `reason` (name the datasheet or reference manual section) |
| `disproportionate-cost` | `reason` |
| `temporary` | `reason`, `issue` (the tracking issue URL) and `expires` (a date, `YYYY-MM-DD`, or an event) |

The nightly and deep runs list `temporary` entries whose date has passed;
the gate never fails on a date.

## Near-miss and semantic copies

Both levels report only: these kinds are never matched against the baseline and
never fail. The presets are in `LEVEL_ARGS` (code_duplication/D-29).

| Level | Adds |
|---|---|
| `nightly` | Near-miss copies: jscpd's `similar` kind, method `ast`, functions with a similar syntax tree at similarity 0.8 |
| `deep` | Also semantic copies: functions an embedding model finds alike, at 0.6 across languages and 0.825 within one |

- `ast` sizes functions by syntax nodes, so `dup.py` drops its copies under 50
  tokens, the gate's minimum. There is no gap merging (`maxGapLines`): its copies
  are the gate's own, merged.
- Each kind is joined into its own groups, reported with its highest similarity
  and the state `reported`. The gate's kinds still show the gate state, from the
  gate's own run.

**The embedding model** (`deep`, 548 MB) is downloaded first when it is missing
(`--semantic-download`), and `deep` says so. It goes into `JSCPD_CACHE_DIR`, or
the platform's cache folder: `%LOCALAPPDATA%\jscpd\cache` on Windows,
`~/Library/Caches/jscpd` on macOS, `$XDG_CACHE_HOME/jscpd` or `~/.cache/jscpd` on
Linux. jscpd keeps the vectors there too, so a later run embeds only changed code.
It keys the vector folder by the canonical checkout path, so `deep` seeds a
missing vector cache in a git worktree from the newest sibling worktree of the
same repository and refreshes the primary checkout's cache afterwards.

**Co-change counts** (`deep`, code_duplication/D-30): the commits that changed two
or more of a group's copies, shown as `xN` in `dup-report.txt` and `cochanges` in
`dup-report.json`. `git log -L` follows each copy's current lines back; the commit
that added a copy is left out, and copies overlapping in one file count once. It
needs a full clone (about 40 s on 4 cores); a shallow clone or uncommitted changes
to a copy's file give no count or a wrong one.

**Priority scores** (`deep`, code_duplication/D-31): `score N` in
`dup-report.txt`, `score` and `reasons` in `dup-report.json`, and the top 10 in
`summary.md` and the tracking issue. The signals and their points are in
[design §11](../../plans/code_duplication/design.md#11-reductions-d-16-d-17); the
critical areas are `critical` in `components.yaml`.

**The trend.** When its `--history` pass fails, `deep` keeps its other reports and
says why in `dup-report.txt`, `dup-report.json` (`trend_note`), `summary.md` and
the issue: `Trend: none (<reason>)`, where the reason is git's `error:` line or
else the last line jscpd printed. A known limit: on Windows jscpd can't check out
an old commit holding a file with a reserved name (such as
`guide/src/content/docs/concepts/aux.mdx`), so a deep run there has no trend when
its last 30 commits reach one. The Linux runs in CI have one.

## Agents

`python tools/dup.py mcp` runs `jscpd --mcp` from the repo root with
`jscpd.json`, looking for exact and renamed copies unless a call names other
kinds; `.mcp.json`, `.codex/config.toml` and `.agents/plugins/jscpd/mcp_config.json` start
it. `python tools/dup.py jscpd -- ARGS` runs any other jscpd command (the
jscpd skills in `.claude/skills/` use it) and exits with jscpd's code. An
`--ignore` in ARGS replaces the config's ignore list rather than adding to it.
