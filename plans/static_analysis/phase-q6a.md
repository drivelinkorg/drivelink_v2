# Q6a — CodeQL and QML style module

The plan for phase Q6a of [Static analysis](roadmap.md#q6a--codeql-and-qml-style-module),
agreed on 2026-12-26. Progress, results and the handoff are in the PR description. It
implements design §7, with D-1, D-2, D-3, D-6, D-20, D-21, D-22 and D-49 to D-54.

**Goal:** CodeQL checks the Python, the JavaScript and TypeScript, and the workflows of every
pull request, and the C++ once a week. qmllint checks the GUI's style module. All start with no
finding, and one command reproduces each on a PC.

**Not in scope:** CodeQL's quality rules (D-49), CodeQL of the C++ on pull requests, qmllint
outside `host/gui/style` (D-1), any change to what a program or a device does.

**Size:** about 1,000 lines. Difficulty 5, importance 5.

## What was measured

At `f92d3296` with CodeQL 2.27.7 in WSL (Ubuntu 26.04, 16 threads), with its widest rule set
(`security-and-quality`), so one run counts for the narrower ones:

| Language | Reads, analyses | Findings, widest set | `security-extended`, our code |
|---|---|---|---|
| Python | 19 s, 50 s | 144: 116 recommendations, 28 errors and warnings | 4 |
| JavaScript and TypeScript | 12 s, 45 s | 0 | 0 |
| Workflows and actions | 11 s, 15 s | 0 | 0 |
| C++, without a build | 147 s, 178 s | 767, of them 24 of severity error | 9 |

- **None is a live bug or a weakness.** The 28 of Python were read one by one, as were all of
  C++'s security rules.
- **Suppressions:** CodeQL has a query that reads `codeql[rule]` comments for every language
  here but the workflows, and GitHub's code scanning doesn't act on them.
- **Vendored code:** `paths-ignore` leaves out files, but C++ headers that ours include still
  get findings.
- **JavaScript** needs Node.js for the TypeScript files. CI's runners have it, WSL doesn't.
- **qmllint:** 62 findings with Qt 6.10.2 (CI) and 63 with 6.12.0 (Windows), in 13 s. The line
  `pragma ComponentBehavior: Bound` in 8 files clears 58. Qt's generated target ends with 0 also
  with warnings; `MaxWarnings=0` in a `.qmllint.ini` makes it fail with both versions.
- M1 of Q1 was done: code scanning holds no analysis.

## Steps

1. **`tools/codeql.py`,** with the pins in `tools/codeql/bundles.json` (version, one SHA-256
   per language) and CodeQL's settings beside it.
   - `install` downloads the bundles from GitHub's `codeql-action` releases, checks each hash
     and unpacks them into the user's cache.
   - A run analyses its languages at the same time and prints each finding as
     `file:line: rule: message` with the rule's document. It leaves out findings in vendored
     files. A crash, or a language without a file read, is a failure and not a pass.
   - It reads the suppressions itself: `codeql[rule] reason` in a comment on the line above. One
     that matches no finding fails.
   - `--count-only` prints no finding, only how many. `--sarif` writes what is left for the
     upload.
   - Tests in `tools/tests/test_codeql.py`, with canned results, so they need no CodeQL.
2. **Suppressions.** `lint` asks for a rule and a reason on `codeql[...]` and refuses the old
   `lgtm` form, also in TypeScript. Tests: `test_lint.py`.
3. **Findings.** The 4 of Python and the 9 of C++ fixed or suppressed with a reason. In C++
   only comments change, because one is in the STM32 boot code.
4. **Pull request check.** `codeql` in `tools/validation/`, with its CI job on a plain runner:
   read permission only, on drafts too, in the `needs` of `ci-passed`. On Windows it runs in
   WSL. It isn't part of `quick` (D-21). Tests: its plan, inputs and job.
5. **Weekly C++.** The check `codeql-cpp`, marked nightly (D-43), and
   `.github/workflows/codeql.yml`: each week, by hand, and on a pull request that changes its
   files. It uploads to code scanning and prints only the count (D-52). A finding or a failure
   turns the run red and opens one issue, `weekly-codeql` (D-53). On a pull request it uploads
   and posts nothing. The test that forbids `security-events: write` allows this one job.
6. **qmllint.** The pragma in 8 files, the other 5 findings fixed, `host/gui/style/.qmllint.ini`,
   and a step in `host-linux` that builds Qt's lint target. Tests: `gui-quick` and the galleries,
   which draw every control.
7. **Docs.** `docs/development.md` (the check, the job, the weekly workflow, how to suppress,
   how to raise the pin), `docs/setup.md` if the setup changes, `host/gui/README.md`, the
   validator README, design §2 and §7.

**Stop and ask** when a finding turns out to be a bug or a weakness, or when the same CI job
still fails after two attempts.

## Gate

- One push with a deliberate finding of CodeQL and of qmllint, where both jobs fail, reverted in
  the next commit.
- One run of `codeql.yml` on the PR.
- No `ci:full`: nothing depends on the architecture. No bench run: no code of a device changes.

## After the merge

- **M1.** Start `codeql.yml` by hand on `main`, which GitHub allows only once the workflow is
  there. **Pass:** the run is green, and code scanning holds one analysis of C++ with no open
  alert.

## Exit criteria

- `codeql` passes on the whole tree and blocks in CI, with its time in the PR.
- The weekly run has no finding, and no public log or issue shows one.
- Qt's lint target passes for the style module with Qt 6.10 and 6.12 and blocks in CI.
- Each suppression names its rule and a reason.
