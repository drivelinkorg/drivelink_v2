# DriveLink tests in VS Code

The hardware tests of `tools/hil.py` in VS Code's Testing panel: the tree of cases, runs with their results, the
runner's questions as dialogs, and the bench commands. It shows, asks and passes on. What may run is decided in
`tools/hil.py` (hw_tests/D-38, hw_tests/D-41).

## Setup

It needs VS Code 1.151 or later, and the Python and bench setup of
[the runner](../../../docs/development.md#automated-bench-runs). `python tools/doctor.py --for bench` shows both.

1. Open the root of the repository as the folder, and trust it.
2. Open the Extensions view and type `@recommended`. "DriveLink hardware tests" is under the workspace
   recommendations. Choose "Install Workspace Extension". VS Code asks once for each folder, so once for each worktree.
3. Open the Testing panel. The tree loads when the panel first shows it.

There is nothing to build: VS Code loads the `.ts` files as they are (hw_tests/D-91). After a pull that changed the
extension, run "Developer: Reload Window".

## Software tests

**DriveLink software tests** lists the unittest cases of the `tools` check, the unittest and pytest cases of
`hil-unit`, and the pytest cases of the host CTest suites named `host-hil-vdev-*`. Select a case or a group and use
its Run button. The panel reports each outcome and links failures to the source. Pytest cases that CI skips are
also listed and report their skip reasons when run. Stop ends the test process and its children.

Use the repository's Python setup with pytest installed. To enable **HIL on vdev**, build the host programs in the
current worktree and refresh the Testing panel. Rebuild them after changing the host or vdev code.

```powershell
python tools/dev.py host build drivelink-cli drivelink-vdev async_probe link_probe
```

The vdev group uses the Python interpreter and test arguments from the configured host build. If CTest's Python
lacks pytest, use the Python environment from the [host setup](../../../docs/development.md#toolchain-locations)
to configure the build. A missing or broken vdev setup affects only its group.

## Hardware tests

| In the panel | Does |
|---|---|
| Run on a case, a group or a board | `hil.py run` with the IDs of these cases |
| Run long profile | Same case selection with `--long`, for 180 s clock cases (hw_tests/D-93) |
| Run All | All cases of both boards |
| Run Changed, Run Failed, Run Everything | `run all --changed --worktree`, `run all --failed`, `run all everything` |
| Stop | Sends the stop. The run stays open until the board is restored |
| Bench Status, Recover | `status --all` and `recover`, in a terminal |
| Refresh | Reads `hil.py list --json` again, as after each run |

- **The tree** is board, group, case. The cases on the S3's generic image have a node of their own, so a group holds what
  `hil.py run s3 GROUP` runs (hw_tests/D-93). A case that says "only in everything" is left out of its group's run. Its
  board, Run All and a click on the case itself run it.
- **Wired cases** need the user's [confirmation of the harness](../../../docs/bench.md#wiring-confirmation), which holds for
  12 hours. Without one the runner asks at the start of the run, and the dialog shows every line of the harness. "skip", or
  closing it, starts the rest, and the runner reports the wired cases as not run.
- **An attended case** starts only when it is the one thing you run, and after a dialog. In any larger selection the runner
  reports it as "needs a person". VS Code doesn't say whether you clicked on a case or on something that holds it.
- **One run at a time.**
- **After a stop** VS Code closes its test run within 10 s. If the restore takes longer, the rest shows in a second one,
  "Restoring the board".
- **A run that breaks off** gives its cases an error with the reason, and offers Recover.
- **Closing VS Code** in a run stops it. The runner lives on and restores the board.

## Contracts

- **`hil.py list --json`** version 2, and the [event stream](../../../host/test/hil/README.md#event-stream) version 1.
  Another version is refused with a message, and a run is stopped.
- **No path here kills the runner.** A stop is the stop line or a closed stdin, since a killed runner can't restore the
  board.
- **`--attended`** is passed only after the user's click in a dialog of that run. Closing that dialog starts nothing.
- **The wiring** is the runner's question, of the kind `wiring`. The panel shows it and passes the click on. It never confirms
  by itself: closing the dialog means "skip" (hw_tests/D-90).
- **No dependency at run time.** The entry point and the two controllers are the only modules that import `vscode`.
  Only TypeScript that Node can strip: no `enum`, no parameter properties, imports with `.ts`.

## Source map

| File | Holds |
|---|---|
| `src/extension.ts` | Start and end, the commands |
| `src/panel.ts` | The Testing panel: items, test runs, dialogs, tasks |
| `src/software.ts` | The software test controller and its runs |
| `tools/panel_tests.py` | Software test collection, execution, and results |
| `src/contract.ts` | The list and the events: types, versions, parsing |
| `src/tree.ts` | The nodes of the tree |
| `src/start.ts` | The cases of a click, the command lines |
| `src/dialogs.ts` | The words and buttons of the dialogs |
| `src/run.ts` | What each event and each end of a run mean for the panel |
| `src/child.ts`, `src/ids.ts` | The runner's process, and its file of case IDs |

## Tests

```powershell
npm --prefix .vscode/extensions/drivelink-tests ci      # once, and after a change of package-lock.json
npm --prefix .vscode/extensions/drivelink-tests test    # in Node, 5 s
python tools/validate.py --only vscode                  # the check: types, Node, a real VS Code
```

- **Recordings.** The tests read `list.json` and `events.jsonl` of [the runner's tests](../../../tools/tests/hil), which keep
  them current. Record them again there, never by hand.
- **In VS Code:** `test/vscode/launch.ts` starts the pinned VS Code in a temporary workspace with fake hardware and
  software adapters. The test answers the hardware dialogs in place of the user.
- **To try a change by hand,** run "Developer: Reload Window" in the window that has the extension.
