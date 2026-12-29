# T7 — VS Code extension

[Roadmap](roadmap.md#t7--vs-code-extension) · Design [§10](design.md#10-vs-code-extension),
[§5](design.md#5-command-and-data-contract) · Decisions D-36, D-38 to D-41, D-49, D-74, D-91 to D-93. Finding
HWT-21.

The hardware tests appear in VS Code's Testing panel and start there. The extension shows and asks; every rule about
what may run stays in `tools/hil.py`.

**Two parts.** Part A is the code, in a cloud session without VS Code, a screen or a board. Part B needs the user's PC
and the S3, with `/bench-run`.

**Beside other phases.** T3, T8, T9a and T10a run at the same time and may merge in any order. Merge `origin/main` before
Part A ends and again before the PR is ready. Of two PRs that meet, the one that merges second adapts:

- **T10a** raises `listing.VERSION`, because `changed` in `list --json` gets other fields. The extension reads only `targets`
  and `notes`. The second records `list.json` again and raises the version that the extension accepts.
- **T8** marks cases that a run of named groups leaves out. `list --json` then has `full_only` on each case. Steps 3 and 4
  read that field from the start and take a missing one as false, so nothing waits for T8.
- **T8** also brings `--long`. If it is on `main` before this PR merges, this PR adds the profile "Run long", which starts the same
  selection with `--long`. Otherwise T8's PR adds it (D-93).
- **T9a** replaces `--confirm-pins` with a stored confirmation and a `question` of the kind `wiring`. If it merges first, step 5
  builds no dialog of its own for wired cases (see there). Otherwise T9a's PR changes the extension.
- **Recordings:** `events.jsonl` and `list.json` are written by their tests. In a merge conflict record them again, never merge by hand.
- **Decision numbers:** T10a has D-78 and D-79, T8 D-80 to D-85, T9a D-86 to D-90, this phase D-91 to D-93.

## Checked before the plan

On 2026-12-29, VS Code 1.151.1 on the bench PC (Node 24.22.3 in the extension host) loaded and activated an extension
whose `main` is a `.ts` file, with `"type": "module"`, a run-time `import * as vscode from 'vscode'`, a relative import that
ends in `.ts`, and `import type`. It was loaded with `--extensionDevelopmentPath`. The same files as an accepted workspace
extension are B1.

## Part A: steps

1. **Contract of the runner.**
   - Each case in `list --json` gets `file` (from the repository root, with `/`) and `line` (from 1). `--hil-collect` in
     `conftest.py` adds the line. New fields don't break a reader, so `listing.VERSION` stays.
   - `tools/tests/hil/list.json` is a recorded list, written like `events.jsonl` with `--write` from the made-up cases of
     `test_list.py`. It holds both boards, a case on `generic`, a wired and an attended case, one that never ran, one that
     failed last, and one whose commit isn't in the checkout.
   - Tests: `test_list.py` compares the file with a new recording; the harness tests check the line of a real case.
2. **The extension's frame** in `.vscode/extensions/drivelink-tests/`, plain TypeScript that Node can strip.
   - `package.json`: `type: module`, `main: ./src/extension.ts`, `engines.vscode: ^1.151.0`, private, no `dependencies`,
     activation on `workspaceContains:tools/hil.py`, no support for untrusted or virtual workspaces. Exact versions of the
     `devDependencies` (TypeScript, `@types/vscode`, `@types/node`, `@vscode/test-electron`) with a lockfile.
   - `tsconfig.json`: strict, `noEmit`, `erasableSyntaxOnly`, `verbatimModuleSyntax`, `allowImportingTsExtensions`.
   - Only the files that talk to VS Code import `vscode` at run time. The others take types at most, so that Node can test
     them: the contract (types, versions, parsing), the tree, the selection, the state of a run, and the child process.
   - `.gitignore` lets `.vscode/extensions/` in and keeps its `node_modules/` out.
3. **The tree,** from `list --json`: board, group, case. A case's item ID is its ID from the list.
   - The cases of the S3's `generic` image stand in a node "generic image" beside the groups (D-93). `everything` is no node:
     it is the board's own item.
   - The label is the test's name; the description has the usual time and the last pass or failure, in the words of
     `hil.py list`. Tags `wired` and `attended`, and "only in everything" for a full-only case. `file` and `line` make a click open the test.
   - It loads when the panel first asks for it, with the refresh button, and after each run. An error of `list` shows in
     the panel with its text.
   - Tests: the leaves for `list.json` are exactly its case IDs, each once; the nodes above; another version is refused with a
     message that says what to do.
4. **A run.** The child is `python tools/devenv.py bench -- python tools/hil.py run TARGET --ids FILE --events --client
   vscode`, with `python3` on Linux as in `tasks.json`, no shell, and stdin, stdout and stderr as pipes.
   - TARGET is the board of the cases, or `all` for more than one. The file of IDs is a temporary one, removed at the end.
     Run All and a board's item name their cases in the same way. Excluded items are left out.
   - **Full-only cases** (T8): `--ids` runs every case that it names, but `hil.py run s3 core` leaves these out. So a group's item
     leaves out its `full_only` cases and shows them as skipped, "only in everything". Run All, a board's item and a case
     picked itself run them.
   - **`devenv.py` in between matters on Windows:** Node kills its direct child when the extension host ends. The runner is
     that child's child, sees its stdin close, and restores the board. A comment in the code says so, and B5 checks it.
   - One run at a time. A second one gets a message.
   - The state of the panel follows the events, by this table:

     | Event | Panel |
     |---|---|
     | `plan` | Its cases are enqueued; one with `reasons` is skipped, with the reasons in its output |
     | `case-start` | Started |
     | `case-result`, `final: false` | Output only; the failure is kept for the case that no rerun comes |
     | `pass` | Passed, with `duration_s`. After a rerun the output names the first failure |
     | `fail`, `error` | Failed or errored, with `message` at `file` and `line` |
     | `deferred`, `stopped` | Skipped, with the reason in the output |
     | `phase`, `note`, `error` | Output of the run |
     | `run-end` | Output with verdict and report. `restored: false` also gives a notification with "Recover" |
     | `end` | The run ends |

   - Cases left without a final result when the run ends: failed with the kept first failure if there is one; skipped after a
     stop, a "skip", or when their board isn't connected; otherwise errored with the run's last error.
   - A process that ends without `end` (wrong arguments, a crash) gives the end of its stderr as the error. Another `v` stops
     the run with a message.
   - **Stop** sends `{"stop": true}`. The run stays open, with "Stopping: the board is being restored" in its output,
     until `end`. When VS Code closes, `deactivate` sends the stop and closes stdin. Nothing ever kills the runner.
   - Tests: the calls on a made-up test run for `events.jsonl`, whole and cut at any byte; each row of the table; each way to
     end; a real child process (a small Python script) for the stop, a closed stdin and a crash.
5. **Questions and buttons.**
   - **Wired cases:** if the selection has any, a modal dialog names their boards and groups, with "Wiring verified", which
     passes `--confirm-pins`, "Run without them" and Cancel. It asks for each run.
     **With T9a on `main`** there is no such dialog and no `--confirm-pins`: the runner asks with a `question` of the kind
     `wiring`, once for a harness. Its dialog shows the lines in the field `harness`; the choices are `confirm` and `skip`.
   - **Attended cases** start only when the user picked the case itself, not its group (D-49): a dialog, then `--attended`. Other
     attended cases of that selection are taken out of the run and shown as skipped. Without a picked one, all are
     passed on and the runner reports them as "needs a person".
   - **`question` events** become modal dialogs with the event's choices. Closing the dialog means "skip" for `long-run` and
     `wiring`, and stops the run for `attended`; the dialog says so. An answer after `question-closed` isn't sent.
   - **Buttons** in the title of the Testing panel, also in the command palette: Run Changed (`all --changed --worktree`), Run
     Failed (`all --failed`), Run Everything (`all everything`), Bench Status (`status --all`) and Recover. The first three ask `list` with
     the same selection first, for the dialog on wired cases, and start nothing if it is empty. The notes of `list` go to the output.
   - Status and Recover run in a terminal of the panel. Recover asks first, since it may reset the H723 through the
     fixture's wire.
   - Tests: the arguments for each choice; no `--attended` for a group, Run All or a button; no `--confirm-pins` without the yes;
     a group without its full-only cases, a board and a picked case with them, and a list without the field.
6. **The check `vscode`** and its CI job (D-92). Follow the
   [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).
   - Three steps: the types, the Node tests, and a test in a real VS Code. Without `node_modules` it is unavailable and
     names `npm --prefix .vscode/extensions/drivelink-tests ci`.
   - The last one starts a pinned VS Code (1.151.1) through `@vscode/test-electron`, with `xvfb-run` where there is no display, on a
     temporary workspace whose `tools/hil.py` and `tools/devenv.py` are small fakes that replay `list.json` and
     `events.jsonl`. It activates the extension, compares the tree, runs one case, and stops a run. It must not touch the real
     runner. `activate()` may return what the test needs to see.
   - Inputs: the extension, both recordings and the validator. The job is Linux with a pinned Node 22, runs on drafts too, joins
     `CI passed`, and caches the download by the version; only `main` saves the cache, as elsewhere.
   - Tests: the validator's own tests of checks and jobs. `dup`, `lint` and `codeql` cover the new files without a new exclusion.
7. **Documents.** A README in the extension (what it does, how to accept it, how to test and change it). In
   `docs/development.md` a section on the test panel beside the VS Code tasks, the check and the job. The index in `docs/README.md`.
   `host/test/hil/README.md` names the new fields and `list.json`. `docs/bench.md` says that the user can start runs from the panel.
   - `doctor.py --for bench`: a line that never fails: the version of VS Code against `engines`, and where the setup is
     described. With a test.
8. **Review,** after CI is green: a fresh subagent runs `/review-pr`. Its findings are fixed in one commit.

## Part B: the user's PC, S3

Nothing new is wired. No step drives a wired pin, so none needs a yes for wired runs. The clicks are the user's. The
agent prepares each step and checks the board and the reports.

- **B0:** `python tools/validate.py --only vscode` on Windows. `hil.py status --all`: the S3 is there, disarmed, without a
  pending recovery.
- **B1, setup:** follow the README in this checkout from the start: accept the workspace extension, open the Testing panel. The tree
  equals `hil.py list s3` and `list h723`. A click on a case opens it at its line. Correct the README where it was wrong.
- **B2, one case:** `test_hardware_smoke` on the normal image. Result and time are those of the report.
- **B3, a group:** `core` on the S3, about 8 minutes: "skip" starts nothing; "start" runs the same cases as
  `hil.py run s3 core`, also with T8's full-only cases on `main`.
- **B4, stop** in a case that has changed the layout. The run ends after the restore. The board is on its image and layout,
  disarmed, without a recovery record. VS Code ends a stopped test run after 10 s: a longer restore shows in a second
  one, "Restoring the board", and Run is refused until it ends.
- **B5, close VS Code** in such a case, once by closing the window and once by ending the extension host's process. The
  runner restores the board both times.
- **B6, a failure:** an uncommitted wrong assertion in a short case. It fails twice and shows its line. Then "Run Failed"
  picks it, and passes once the assertion is right again.
- **B7, an attended case:** an uncommitted case that asks two questions through `person`. Its group leaves it out. Picked itself, it asks;
  Cancel stops the run and restores the board. Picked together with another case, it isn't started.
- **B8, wired cases:** `measured` on the S3. Cancel starts nothing; "Run without them" reports all nine as not run.
  With T9a on `main`: the same through the runner's question, with nothing confirmed.
- **B9, buttons:** all five are in the title of the panel and in the command palette. Run Changed, Bench Status, and Recover without a pending recovery. Run Everything only up to its dialog, then
  Cancel.

Each run gets its row in the [hardware log](../hardware-log.md). The stops and the made-up cases share one row.

## Gate

- `ci:full` once, for the new check, when Part A is done.
- Part B passes. Then `python tools/pr.py ready`.

## Exit criteria

- The user starts, stops and answers from the panel, for a case, a group and everything.
- The tree is what `list --json` says, and a test holds that.
- Closing VS Code in a run leaves a restored board.
- No path of the extension starts an attended case that wasn't picked, or a wired case without the user's yes.
- A group in the panel runs the cases that `hil.py run` runs for that group.
- A changed event or list format fails a test here.

## Not in this phase

- `--long` itself, which T8 brings. The profile "Run long" comes with whichever of the two merges second (D-93).
- Stored wiring confirmations (T9a), several boards at once (T14), other tests in the panel (T20, T21).
- The checks outside the runner (`other` in the list) stay in `hil.py list`.
