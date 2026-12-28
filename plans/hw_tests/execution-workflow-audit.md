# Execution workflow audit

How hardware tests are started, how the schedule performed, what depends on it,
and what manual runs from VS Code would need. Intended direction, from the user:
no scheduled hardware runs; tests started by hand from VS Code.

## Workflows that involve hardware

| Workflow | Where | Trigger | State |
|---|---|---|---|
| `hil.yml` | Private `drivelinkorg/drivelink-hil-ops` | `47 22 * * *` UTC, gated by `HIL_NIGHTLY_ENABLED` | **On** (`true` on 2026-12-27) |
| same | same | `workflow_dispatch` with branch and SHA | Works; 6 runs, all on 2026-12-08 |
| `hil-unit` job | Public `ci.yml` | Every PR as selected | Offline tests of the harness. Software only |

No public workflow can target the bench runner
(`tools/tests/test_hil_workflows.py` enforces it).

**Not hardware, not in question:** `ci.yml` and its monthly run, `codeql`, `dup`,
`feedback`, `fresh-setup`, `sanitizers`, `size-trend`, the vdev HIL tests and the
offline harness tests.

## Repository responsibilities

| Public repository | Private repository |
|---|---|
| Runner, cases, library, docs, hardware log, offline tests | Schedule, dispatch, runner registration, artifact storage, App key and PR comment |
| Local runs by hand or agent | `tools/hil_workflow.py`: resolve the SHA, fetch the source, `hil.py run --suite nightly --build-host`, `review`, `log` |

The split exists because a self-hosted runner must not run code from public
PRs. Without any CI-started hardware run, that reason goes away, and so do the
runner service, the App and its key.

## Scheduled runs, 2026-12-09 to 2026-12-27

19 runs: **3 passed, 13 failed, 3 cancelled.**

| Cause | Runs |
|---|---|
| Board not connected; every case deferred | 7 (12-12, 15, 16, 18, 21, 24, 27) |
| CLI `info` timeout | 2 (12-14 during the run, 12-23) |
| Stale build configuration of the generic image | 1 (12-25) |
| Fixture port missing | 1 (12-26) |
| Failed after 30 s; reason not recovered | 1 (12-11) |
| Bench job failed after 10 min without a report; reason not recovered | 1 (12-19) |
| Cancelled or interrupted | 3 (12-17, 20, 22) |

- **No retained nightly found a firmware defect.**
- The host is built before the board is checked: 6–17 min on a night without a
  board (HWT-19).
- GitHub started the jobs 3 to 17 h late, so they landed in working hours.
- **S3 only.** The two-board version is
  [open PR 2 of the private repository](https://github.com/drivelinkorg/drivelink-hil-ops/pull/2)
  since 2026-12-14. `docs/development.md:924` already describes it.
- The goal of three passing nights in a row was never met. `s3-scheduled-nightly`
  and `two-board-dispatch` are still open checks.

**Root cause** ([user, 2026-12-27](open-questions.md#answered-by-the-user-2026-12-27)):
the bench was never properly set up for the nightly. The numbers therefore
measure an unprepared bench, not the runner or the idea of a schedule.

## What depends on the nightly

The user requires no hardware evidence for a release for now
([user, 2026-12-27](open-questions.md#answered-by-the-user-2026-12-27)), so the
missing gate below is an accepted state.

| Dependent | How | If schedules stop |
|---|---|---|
| `hil.py release-check` | Needs a report of suite `nightly`, S3, unfiltered, exact SHA, clean, both images | Keeps working: it reads any local run folder, however started. The name misleads |
| Release steps, `docs/development.md:1383` | Manual step | Needs a hand-started full run |
| `release.py`, CI `release` job | **Do not check it at all** | No change; the gap exists today |
| H723 | **Not in the release check** | Gap exists today |
| Hardware checks `s3-scheduled-nightly`, `two-board-dispatch` | Their subject is the schedule | Obsolete, or rewritten |
| `plans/hil_automation` phase B1, phase E gate ("passing in the nightly") | Wording and one unticked box | To be redefined |
| `docs/bench.md` "Scheduled Windows bench" | Setup and rules | To be removed or reduced |
| Artifact upload, 30 days | Only copy outside the bench PC | Lost; see evidence |
| PR comment by the App | Dispatch only | Lost; `hil.py log` and the PR text remain |

`HIL_NIGHTLY_ENABLED` contradicts the doc today: the doc says to keep it unset
until qualification passes, and it is on.

## Implications of retiring scheduled runs

- **Loses little evidence:** 3 useful runs in 19 days, against more than 90
  passing hand-started ones.
- **Loses one safeguard:** a check of `main` after merges that nobody has to
  remember. Something must say when the last full run of each board was, or
  regressions between PRs will show late. `hil.py status` shows the latest report
  of a board, not its last full run.
- **Removes work:** the runner service, a second checkout, `--build-host` in its
  present form, the App, the drift between two repositories.
- **Keeps a choice:** manual dispatch could stay for remote starts. It has not been
  used since the first day.
- **Exact-SHA evidence** came from the fetch step. Local runs record the SHA and
  a dirty flag, which `release-check` already tests.

## Starting tests by hand today

| Goal | Command | VS Code task |
|---|---|---|
| S3 or H723 suite | `hil.py run [--board h723] --suite …` | none |
| Changed paths | `hil.py run --affected origin/main` | none |
| One case | `hil.py run --only EXPR` | none |
| Same case on both boards | Two commands | none |
| Bootloader and recovery | `hil.py run --board h723 --suite recovery` | none |
| Fixture | `hil.py run --suite fixture`; H723 adds `--confirm-pins` | none |
| Wired aux | `aux_hil_bench.py` with 6 to 12 arguments per case; no group | none |
| Main × aux pair | Not selectable by name | none |
| Everything | No single command | none |
| State, lock, recover, review, log | `hil.py …` | none |
| H723, F411, fixture, aux flash | `bench_fw.py …` | none |
| S3 flash, JTAG, CLI info and status | – | yes |

`.vscode/tasks.json` has 40 tasks: 6 S3 firmware, 6 S3 JTAG, 2 CLI on a board,
2 GUI on a board, and otherwise software. `launch.json` debugs the S3 only. The
Test Explorer isn't configured for the HIL pytest folder.

## What VS Code runs would need

| Need | Today | Gap |
|---|---|---|
| Pick board, suite, case, aux, bus | Flags of 4 programs | One command line with these axes, or a picker. VS Code inputs offer fixed lists or a command from an extension; a script can't fill a list by itself |
| Group runs across boards | None | A run plan with several boards, in order or parallel |
| Main × aux combinations | None | `aux-pair` as a real suite |
| Bench configuration | `DRIVELINK_BENCH_INVENTORY` or machine config | Works; tasks inherit it through `tools/devenv.py` |
| Environment | `devenv.py <profile>` | Works |
| Results | `report.json`, `runner.log`, JUnit | Readable summary or HTML; a problem matcher; Test Explorer reads only its own runs |
| Prompts | `input()` in a terminal task | Works in a VS Code terminal, since that is a TTY |
| Cancel | Ctrl+C is handled: the runner stops children and restores | Closing or killing the task terminal ends the process without restore; the recovery record then blocks the next run until `recover` |
| After an interruption | `hil.py recover RUN` | A task that finds the pending run by itself |
| Two tasks at once | Board locks refuse the second | Fine, apart from HWT-07 |
| Approval | `--confirm-pins`, prompts | A person starts the task, which may itself count as approval: a policy question |
| Agents | Same CLI | Tasks must stay thin wrappers, so an agent and a person run the same command |

### Possible task sets (not a selection)

| Set | Tasks |
|---|---|
| Minimal | Status, affected (each board), full run (each board), recover, review last |
| By area | Core, outputs, update and recovery, aux pair, fixture, each with a board picker |
| Test Explorer | pytest discovery with `--target bench`; loses the runner's build, flash and restore unless it calls the runner |

**Trade-off:** many tasks are easy to find and hard to maintain; one parameterized
command is the reverse. A command with named presets, listed by the tool itself
and reachable from a few tasks, sits between.

## Evidence retention

| Evidence | Where | Kept |
|---|---|---|
| Runner folders | `C:/hil/state` on the bench PC | No limit, no backup, no index |
| Ad hoc session folders | Same place, free layout | Same; include scripts that exist nowhere else |
| Private artifacts | GitHub | 30 days |
| Hardware log | Repository | Permanent; many rows point to `C:/hil/...` paths that only this PC has |
| PR description | GitHub | Permanent, numbers only |

- If scheduled uploads end, the bench PC holds the only raw evidence.
- `aux_hil_bench`, `pin_drive_bench` and `h723_uart_bench` reports are not
  understood by `hil.py review` or `log`; their rows are written by hand.

## Finding things

- Hardware commands are described in `docs/bench.md` (1440 lines), in
  `docs/development.md`, `host/README.md`, `host/test/README.md` and
  `host/test/hil/README.md`. No page lists all runnable hardware tests with their
  board and wiring; [the inventory](test-inventory.md) had to be assembled from
  code.
- Names carry history: `bare`, `bare-bench` (an image, not a bench), `nightly`
  (hand-started most of the time), `aux-pair` (empty), checklist IDs such as
  `C2B-*`, `M10B-*`, `S5-*` from old phases.
- An agent must read about 1,400 lines before its first wired aux run.
