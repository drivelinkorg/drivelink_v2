# T6 — Names, list and events

[Roadmap](roadmap.md#t6--names-list-and-events) · Design [§4](design.md#4-names),
[§5](design.md#5-command-and-data-contract) · Decisions D-19, D-37, D-43, D-49, D-70 to D-74.
Findings HWT-13, HWT-18, HWT-19, HWT-25.

**Branch.** Built on T4's open branch, `hw_tests-phase-t4`, beside T5 ([PR 535](https://github.com/drivelinkorg/drivelink_v2/pull/535),
D-71). The PR goes into that branch. Changes of T4 and T5 come in by a merge, never a rebase. T5
merges before T6. Once both are in `main`, the base of the PR becomes `main`.

**Two parts.** Part 1 is the code, in a cloud session without a board. Part 2 is the bench, with
`/bench-run` on the bench PC.

## Steps

1. **Groups on the cases.** `host/test/bench/groups.py` holds the group names of design §4 with one
   line each. The `hil` marker takes `group=` (required) and `attended=` (default false);
   `conftest.py` refuses an unknown or missing group and exports both in the metadata.

   | Group | Checklist IDs |
   |---|---|
   | `core` | `HIL-CORE-SMOKE`, `HIL-PROTOCOL`, `HIL-CORE-LAYOUT`, `HIL-IDENTITY`, `HIL-CAPTURE-MOCK`, `HIL-TESTGEN-MOCK`, `HIL-CONFORMANCE`, `HIL-CONFORMANCE-GPIO`, `HIL-AFFINITY`, `HIL-STACK-NORMAL`, `HIL-STACK-BENCH`, `HIL-H723-CDC`, `HIL-H723-STACK` |
   | `safety` | `HIL-SAFETY`, `HIL-SAFE-MODE`, `HIL-SAFETY-BENCH`, `HIL-WATCHDOG`, `HIL-MOTOR-MOCK`, `HIL-MOTOR-STALL` |
   | `outputs` | `HIL-MOTOR-FUNCTION`, `HIL-MOTOR-POOL`, `S5-1-FUNCTION`, `S5-1-POOL`, `HIL-H723-MOTOR`, `HIL-H723-SHARED`, `HIL-SERVO-VDEV` |
   | `buses` | `HIL-IMU-MISSING`, `HIL-AUX-BARE` |
   | `clock` | `HIL-CLOCK`, `HIL-SOURCES`, `HIL-H723-TIME` |
   | `link` | `HIL-LINK-RATE`, `HIL-UART-APP` |
   | `update` | `HIL-OTA`, `HIL-OTA-VDEV` |
   | `recovery` | All of `test_h723_recovery.py` |
   | `measured` | All `C2B-*` and `M10B-*`, `S5-2` |
   | `aux` | `HIL-AUX-VDEV`, `HIL-AUX-LOOP-VDEV`, `HIL-AUX-UPDATE-VDEV` |

   Tests: every collected case has a group; an unknown one is refused; the ledger is unchanged.

2. **Selection.** `run TARGET GROUP...` replaces `--suite` and `--board`.
   - TARGET is `s3`, `h723`, the inventory name of a main, or `all`. Several groups may be named;
     without a group, `--ids`, `--failed` or `--changed`, the command prints the groups and exits.
     The other commands take the same optional TARGET in place of `--board`.
   - A group runs its cases on every image they name, in the order of the adapter's images.
     `everything` also runs the normal-image cases on `generic`, as `nightly` does today (T8 changes
     that), and `--generic` adds the unwired ones for named groups. `--only` stays and combines.
   - The recovery cases always get a pytest session of their own, after the others. The fixture may
     pulse NRST in the restore under the same conditions as today, without a suite name.
   - **Wired cases** (equipment tag `fixture`) need `--confirm-pins` on both mains (D-70). Without it
     they are reported as not run, with that reason, and the rest runs.
   - A case ID is `TARGET NODE[@IMAGE]`, for example `s3 test_core.py::test_hardware_smoke@normal`.
     `--ids FILE` reads one on each line. `--failed` takes the cases whose last kept result is a
     failure or an error. Neither accepts an ID that no case has.
   - `--changed [BASE]` (default `origin/main`, with `--worktree` as today) keeps the rules, rewritten
     to groups, images and `-k` terms, and selects the same cases as before (D-72).
   - `all` runs the connected mains one after the other, each with its own lock, report and restore
     (D-37). A main that isn't connected is named and skipped. The exit code is the worst one.
   - The port is looked for before anything is built, for every target.

   Code: `tools/hilrun/selection.py` and `tools/hilrun/changed.py`. `tools/hil/` can't be the name:
   it would hide `hil.py`. Tests: `tools/tests/hil/`. A script that isn't committed compares old and
   new selection for every suite, and for `--changed` on one path of every rule and the last 50
   merged PRs, on both boards; the PR holds its result.

3. **Report, schema 2, and history.** `tools/hilrun/history.py`.
   - `run` holds target, groups, filters, `confirm_pins`, `attended`, client and `stopped`; `suite`
     goes. Each attempt holds start, end and waiting time; `questions` holds each question with its
     times, answer and who gave it.
   - A stopped run has the verdict `stopped` (exit 2) unless a case failed. The case that was cut off
     is `stopped` too, and counts neither as a run nor as a failure.
   - Counts, last results and typical times come from the reports of both schemas, by node ID and
     image. Files without a `run` in the same folder (aux reports) are left out. `review` and `log`
     take schema 2 only and say so.

   Tests: reports of both schemas, a broken one, an unknown commit, a stopped run.

4. **`list`.**
   - `list` prints each target with its groups: number of cases, wired, attended, typical time and
     when it last passed. `list TARGET GROUP...` prints the cases. It takes the same filters as
     `run`, so `list --changed` replaces the command `affected`.
   - Each case has its last result with commit, date and distance to `HEAD`. A group shows the oldest
     last pass of its cases, how many never passed and how many failed last (D-73).
   - `list --json` holds the same with a version number. `list` needs no board, lock or CLI.
   - `host/test/hil/other_checks.toml` lists what stays outside the runner: the GUI, agent, Pi and
     robot checks, and the bench programs with the phase that moves them. A test checks its paths.
   - `status` and `status --all` show the last pass of each group.
   - Typical time is the median of the last ten passes. Expected time adds overhead for each case
     and image, which are numbers of the adapter (performance audit). Cases without a time are
     counted apart.

   Tests: text and JSON from made-up reports; `list` works without an inventory.

5. **Events, answers and stop.** `tools/hilrun/events.py` and `tools/hilrun/child.py`.
   - `run --events` writes one JSON object for each line on stdout and nothing else there. Every
     object has `v`, `event` and `time`:

     | Event | Fields |
     |---|---|
     | `plan` | Boards; cases with ID, group, wired, attended, expected time, and the reasons if one doesn't run; total expected time |
     | `question`, `question-closed` | ID, kind (`long-run`, `attended`), text, choices, case; then choice and who answered |
     | `phase` | Target; `preflight`, `build`, `flash`, `test`, `rerun` or `restore`; image |
     | `case-start`, `case-result` | Case ID, attempt; then verdict, times, message, file and line, evidence, and whether it is final |
     | `note`, `error` | Text |
     | `run-end`, `end` | One `run-end` for each board: verdict, report, restored, stopped. Then `end` with the exit code |

   - stdin takes `{"answer": ID, "choice": TEXT}` and `{"stop": true}`. A line that is neither gives
     an `error` event. A closed stdin is a stop. Without `--events`, stdin isn't read except for
     attended questions.
   - Without `--events` the terminal shows the same events as text, so progress is live there too.
   - The pytest child appends its events to a file in the batch folder, which the runner follows. The
     runner sends answers and the stop through the child's stdin. On a stop the child interrupts
     the running case, so its fixtures restore the layout. If it isn't gone after 30 s the process
     tree is killed, and the restore repairs the layout from the case's record, as now. The H723's
     recovery cases get 2 minutes: their cleanup installs the normal image again, and a kill in it
     leaves an image that the restore refuses. The child also stops when the runner dies.
   - A stop during a build or a flash takes effect when that step ends. A restore is never cut short.
     Ctrl+C works as today.
   - With `--events`, an unwired run that is expected to take more than 5 minutes asks `long-run`
     first (D-39). A terminal run doesn't ask.

   Tests: `child.py` against a real child process in `tools/tests/test_hil_child.py`, which CI runs
   on Linux and Windows (`hil-unit` runs on Linux only): a stop in `time.sleep`, a child that ignores
   the stop, a closed pipe, an answer. Stops in each phase against the fake bench; the recorded
   stream of a whole run as a file that T7 can use.

6. **Attended cases** (D-49, D-74).
   - `--attended` starts them. Without it they are listed as "needs a person", also when `--ids`,
     `--failed`, `--changed` or `everything` picked them.
   - Before the lock, the runner refuses `--attended` unless stdin and stdout are a terminal without
     `--events`, or the client names itself with `--events --client vscode`.
   - The fixture `person` asks from inside a case: `person.ask(text, choices)`. The waiting time is
     recorded and doesn't count towards the timeout of the session. Direct pytest defers attended
     cases.

   Tests with a made-up case: no selection starts it alone; an agent, a pipe and a plain event
   client are refused before the lock; question and answer pass through a real child.

7. **`recover` finds the run itself.** `recover [TARGET]` reads the pending records and restores each
   board that has one. The argument RUN goes, and the printed command changes with it. The checks
   before and after stay as they are.

   Tests: no record, one, both boards, a record whose run folder is gone.

8. **Removals and docs.** Gone: `--suite`, `--board`, `--affected`, `affected`, `--build-host`,
   `--ci-result`, `release-check`, their code and tests. No aliases (D-19).
   - `docs/bench.md` (suites, wired runs, "Scheduled Windows bench"), `docs/development.md` (bench
     runs, private workflow, release step), `docs/adding-a-module.md`, `docs/bench.example.toml`, the
     READMEs that name a suite, and the `/bench-run` skill.
   - `host/test/hil/README.md`: groups, `list`, the event stream, stop, attended cases.
   - Open checks in `plans/hardware-checks` that name a suite; `s3-scheduled-nightly` and
     `two-board-dispatch` are deleted as obsolete (D-43). The sections of `hil_automation`'s design
     that later phases read get the new names. Phase plans, logs and handoffs stay.
   - Notes for T7 (event format, recorded stream), T9a (`--confirm-pins` on both mains) and T10 (the
     rules' new place).
   - `tools/tests/test_hil_workflows.py` keeps the rule that no public workflow uses the bench.

9. **Take T5 in.** When the code of T5 is done (all steps of its Part 1 ticked), merge
   `hw_tests-phase-t5` into this branch.
   - Its new cases get groups: `HIL-H723-STACK-BENCH` in `core`, `HIL-LOOP-ATTRIBUTION` in `safety`,
     the startup images in `recovery`, the S3's OTA case in `update`. Design §4 puts the startup images in
     `safety`; they need the fixture and the recovery images, so they stay with the recovery cases,
     and the design is corrected.
   - T5's path rules for the H723 (its D-68) and its `recovery` with the `bench` cases become groups
     and images. The comparison of step 2 runs again, now against T5's rules.
   - `--ota-baseline` and `--ota-candidate` are gone with T5. Its docs that name suites get the groups.
   - `hil.py recover` keeps what T5 adds for a cut-off OTA run, and a stop during that case uses it.

   Tests: T5's own tests pass with the new names and no other change to what they assert.

Steps 1 to 8 don't wait for T5. If T5's code isn't done after step 8, the session says so and stops
there; step 9 follows when the user asks.

Estimate: 3500 changed lines. If it passes 4500, stop after step 4 and agree a split with the user.

## Gate

The affected CI jobs; no `ci:full`. In the PR: the table of every old suite and case with its new
group, and the comparison of step 2.

## Part 2: bench

Starts after Part 2 of T4 and of T5 have passed and their fixes are merged into this branch. Both
boards have wiring on them today, so ask the user before each run.

- **B1, S3:** `run s3 core safety outputs buses clock link update`. The same cases and verdicts as
  T5's `bare-bench`, plus the 22 cases of the UART app.
- **B2, S3:** `run s3 measured` starts nothing. With `--confirm-pins` it passes.
- **B3, H723:** `run h723 everything --confirm-pins`. The same cases and verdicts as T5's
  `bare-bench` and `recovery`, plus the measured ones.
- **B4, stop, on the S3:** in a build (stop line), in a case that has changed the layout (closed
  stdin) and in a later case (Ctrl+C); on the H723 once in a case. Each time the board is back on its
  image and layout, disarmed, with no recovery record.
- **B5, recover:** kill the runner in a case on the S3. `recover` without an argument restores it.
- **B6:** `run all core`, `list`, `status --all`, and `run s3 --failed` after a case that was made to
  fail.

**User, before the merge:** retire the private repository (D-43). The nightly is on and calls options
that this phase removes: set `HIL_NIGHTLY_ENABLED` to `false` first. Then remove the runner service,
revoke the App key, close pull request 2 there and archive the repository.

## Exit criteria

- Every old suite and case has a group, and old and new selection are equal.
- A run stopped at three points restores the board.
- No attended case starts without `--attended`, and no agent or plain event client can answer one.
- The event stream is described in `host/test/hil/README.md`, with a recorded example.
- No old suite name or removed option is left outside frozen records.
