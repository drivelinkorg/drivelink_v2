# Duplication gate (`tools/dup.py`)

[jscpd](https://github.com/kucherenko/jscpd) 5.4.4 finds copied code;
`tools/dup.py` joins its findings into copy groups, tags them with
components and compares them with the baseline in this folder. The design
is in [plans/code_duplication/design.md](../../plans/code_duplication/design.md)
(§2 to §7); the decisions are D-1 to D-23 in its `decisions.md`.

## Commands

```text
python tools/dup.py gate                    # what CI runs: exit 1 on a new, grown or stale copy
python tools/dup.py nightly                 # adds near-miss copies; reports only
python tools/dup.py deep                    # adds semantic copies; reports only
python tools/dup.py update                  # refresh the baseline after a move, rename or removal
python tools/dup.py update --init           # record today's copies (only when there is no baseline)
python tools/dup.py accept FILE:LINE --category CATEGORY --reason "why" [--measurement TEXT]
                                            [--issue URL --expires WHEN]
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
| `dup-report.json` | Every group: kind, tokens, places (file, lines, component), components, cross-component flag, state and category, and the stale baseline entries |
| `summary.md` | Per component: groups, duplicated lines, `existing` entries, and the change against the baseline (the CI job summary) |
| `jscpd-report.json`, `jscpd-report.sarif` | jscpd's own reports; CI uploads the SARIF to code scanning |

## Files

| File | Holds |
|---|---|
| `jscpd.json` | jscpd's settings: formats (`.qml` read as JavaScript), mode `weak`, `ignoreIdentifiers: consistent`, 50 tokens and 5 lines (D-22), the ignored vendored and generated code and this tool's test data |
| `components.yaml` | Path prefixes and their component names, and the isolated folder pairs with their reasons (passed to jscpd as `skipIsolated`) |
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

Acceptable duplication (design §6, `docs/development.md`):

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
