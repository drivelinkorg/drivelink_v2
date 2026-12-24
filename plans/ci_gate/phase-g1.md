# G1 — Rules, `quick`, single tests and the tool tests

Agreed with the user on 2026-12-24. Scope: [roadmap](roadmap.md), design §2 to
§4. Decisions D-1 to D-5, D-10, D-12, D-15 and D-18.

## Measured first

- `gen` without its tests takes 3.9 s; the rest of its 195 to 452 s is tests.
- `test_affected.py` takes 79 s alone, most of it one git commit per case.
- The files each test opens were traced with a Python audit hook. Most tests
  read `tools/` and a short list of other files; a few check the repository's
  own content.
- CTest's JSON leaves out the command of a test whose program isn't built, so
  `host test` reads the programs from `CTestTestfile.cmake`.

## Steps

1. **Runner.** `tools/unit_tests.py [FILTER]`: one process per test file, four
   at a time, with `unit_test_env()`. Fails when a file or the filter runs no
   test. Tests: a failing, an empty and an unmatched file in a temporary folder.
2. **Repository tests** (D-18) move to `tools/tests/repo/`: `gen` runs those
   about code, `docs` those about plans and skills. No test is dropped.
3. **`tools` check** with the traced inputs, `.github/` included, and the CI jobs
   `tools-linux` and `tools-windows`, which a release needs too.
   `test_affected.py` passes file names straight to the selection where the case
   is about paths; the cases about git keep real git.
4. **`quick`** is `gen`, `docs` and `dup`. `doctor --for quick` asks for no
   compiler. `docs/setup.md`, and with it the weekly fresh-setup run, names the
   checks that compile.
5. **`tools/dev.py`**: `native test`, `aux-native test` (part of a test's name, or
   a pattern with `*`) and `host test` (a CTest regex) build only the programs
   the tests need, with at most four jobs and no build slot, and fail when no
   test ran. Tests: name lookup, target choice, the job cap, no match.
6. **Report:** a `test` step records `lock_wait_seconds`, the wait before its
   check started included.
7. **Rules and docs:** design §2 in the root `CLAUDE.md`,
   `docs/agent-workflow.md`, `docs/development.md`, the skills, `README.md`,
   `docs/setup.md`, `docs/adding-a-target.md`, the VS Code tasks and the
   `workflow.md` files that ask for a local Windows run.

## Gate

- The PR selects every CI job in `amd64`. No `ci:full`, no bench run.
- The PR records the times of `quick`, `gen` and `tools` before and after, on
  Windows and in CI.

## Exit criteria

- `quick` compiles nothing and takes about a minute or less on the PC.
- Every test that `gen` and `docs` ran before still runs in a CI job.
- Each single-test command runs one test and fails on a filter without a match.
- No rule or skill asks for a local suite or a local Windows run.
