# Q7e — Splits in the GUI

The plan for phase Q7e of [Static analysis](roadmap.md#q7e--splits-in-the-gui), agreed on
2026-12-28. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-4, D-5, D-66, D-67, D-74 and D-75. Planned on the PC, built in a cloud session.

**Goal:** no function of `host/gui` is above the complexity limit of 75, and the limit then blocks there.

**Not in scope:** any change to the order of close, ARM, DISARM and lease steps, to what a stale reply may do, to
a text, or to QML. `setupLoopStats` stays beside `Context::configureSub`, which does nearly the same: joining them
changes its errors. No move to other threads, and no new lock.

**Size:** about 3,000 to 3,500 lines, mostly moved. Difficulty 6, importance 6.

## What was measured

At `1389a10c`, with clang-tidy 22.1.8 and a gcov run of the `gui-*` tests on Windows:

| Function | File | Complexity | Lines that no test ran |
|---|---|---|---|
| `main` | app/main.cpp | 459 | not measured |
| `open`, with a lambda of 79 | connection.cpp | 123 | 9 of 110 |
| `refresh` | connection.cpp | 116 | 5 of 95 |
| `syncMonitor` | connection_monitor.cpp | 102 | 16 of 102 |
| `setupLoopStats` | connection.cpp | 98 | 18 of 85 |
| `finishClose` | connection.cpp | 95 | 23 of 101 |
| `otaView` | ota_model.cpp | 93 | 0 |
| `sendParam` | connection_layout.cpp | 85 | 9 of 73 |
| `runOp` | connection.cpp | 83 | 20 of 86 |
| `LayoutTree::reset` | layout_model.cpp | 81 | 0 |

`main` is nearly all the screenshot mode. The CTest `gui-screenshots` renders 2 of the 51 scenarios of
`scenarios.py`. A ready PR also renders those of the guide and compares nothing.

What those lines are. A Windows run has no agent and no simulated serial port, so first check on Linux which of
those marked (L) its tests run:

| Function | Not run |
|---|---|
| `open` | (L) the agent's Hello and record, the failure text of the Agent tab |
| `refresh` | (L) a boot without a lost link and its notice, a remembered agent; the uptime guess of a Retry without an earlier uptime |
| `setupLoopStats` | A device without run-time signals; a refused group, also a stale one; a boot during the setup; a setup that fails as a whole; a session that takes no request |
| `syncMonitor` | A refused clear or group; a boot during the setup; a failed setup with its note and its retry after 2 s; a session that takes no request |
| `finishClose` | (L) the agent's closing reason; a close before plant identification wrote its mode back, by a loss and by Disconnect; a failed Retry; a close while a reboot is expected; an unconfirmed DISARM |
| `runOp` | Every refused or unanswered request: a refused SAVE, a refused REBOOT, SAVE done but REBOOT refused, a REBOOT without an answer; a session that takes no request; (L) the close 250 ms after a new serial rate |
| `sendParam` | The block during a link trial and during a write of the same value; a session that takes no request; (L) an edit held for the lease holder |

## Steps

1. **The evidence before** (nothing committed): in a worktree of `origin/main` at the branch's base, build the
   `linux` preset in CI's `host` image and render every scenario of `scenarios.py` and `remote_scenarios.py` twice,
   into `before-1/` and `before-2/`. The pixels that differ between the two are live content.
2. **Tests on the old code,** in a commit of their own:
   - A CTest `gui-options` (`host/gui/tests/options.py`): each refusal of `main()` with its message and exit code 2,
     and that a refused start needs no device. Its cases are in the table below.
   - Cases in `test_backend.cpp`, `test_monitor.cpp` and `test_remote.cpp` for the lines above that Linux doesn't run
     either, those of `finishClose` and `runOp` first. vdev can drop requests and replies
     ([its scenarios](../../host/vdev/README.md#scenario-controls)), and a second client can cause a refusal. A line that no test can reach moves unchanged, and the PR names it.
3. **`main`.**
   - `app/options.{hpp,cpp}`: the option definitions and one function that turns them into a struct or a refusal. All
     refusals come before the window opens, in today's order (D-74).
   - `app/screenshots.{hpp,cpp}`: a class with the stages, the capture and the polling, and the stages of the shell,
     the layout and the remote screens. `app/screenshots_update.cpp` has those of the firmware and aux updates,
     `app/screenshots_live.cpp` those of Monitor, manual command, Tune and identification.
   - `main.cpp` keeps the console, the engine, the theme, the window and the start of the connection. Its `_WIN32`
     branches move or stay unchanged: the cloud can't analyse them.
   - Tests: `gui-options`, `gui-screenshots`, and every scenario once.
4. **`open` and its opener thread** go to `backend/connection_open.cpp`: the reset of the last connection's state, and a
   private nested struct with one function per part of the thread (session, publication, diagnostics, model,
   failure). Each part still posts to the GUI thread at the same point, and checks `current(c)` there.
   - Tests: `gui-backend` (`disarmBeforeSessionPublication`, `observeDuringSlowDiscovery`, `disconnectDuringDiscovery`,
     `protocolMismatch`, `workerThreadExitNoFaults`), `gui-remote`.
5. **`finishClose`** goes to `backend/connection_close.cpp` with `disconnectDevice`, `clearAndClose`, `retry` and
   `reconnectAfterReboot`: the agent's reason, the end of the session with the drain, the reset, the end of a run, what
   is remembered after a loss, the reconnect decision and the reports, in this order.
   - Tests: `gui-backend` (the close, loss, reconnect and link-trial cases), `gui-tune`, `gui-remote`,
     `gui-aux-update`.
6. **`setupLoopStats`** goes to `backend/connection_loop_stats.cpp` with `pollLoopStats`: the stale groups, one loop's
   group, and the result on the GUI thread. **`syncMonitor`** is split where it is in the same way: the slots that
   stay, the ones cleared, one loop's group, the result.
   - Tests: `gui-backend` (`foreignSubscriptionsAreNotReused`, `multipleLoopsAndNoValueWrites`,
     `bootDuringCommandSetup`), `gui-monitor`.
7. **`refresh` and `runOp`** are split in `connection.cpp`: `refresh` into the new boot, the pending save, the
   diagnostics, the status, the remembered device, the link trial and the group setup; `runOp` into the reboot
   expectation, the request, the refusal and the success.
   - Tests: all of `gui-backend`, `gui-remote`, `gui-aux-page`.
8. **`sendParam`, `otaView` and `LayoutTree::reset`** are split where they are: the block reason, the change text and
   the reply; the steps, the versions, the texts and the details; the wiring, the parents and the rows.
   - Tests: `gui-backend` (`layoutOperations`, `deviceSettingsOperations`, `otaViewModel`, `layoutLogic`), `gui-drive`.
9. **The limit blocks:** `host/gui/` leaves `NOT_SPLIT_YET` in `tools/tidy.py`. Tests: `test_tidy.py`.
10. **The evidence after:** every scenario once on the branch, compared with `before-1/` outside the live pixels.
    Each other difference is looked at and explained, or fixed.
11. **Docs:** the GUI's README (source map, screenshots, tests), `docs/development.md` (`gui-options`), design §6,
    roadmap, `tools/dup/baseline.yaml`, `python tools/decisions.py`.

A split function should end at about 40 or below, so that the next case doesn't pass the limit. A new file name also
goes into `host/gui/CMakeLists.txt` or `host/gui/app/CMakeLists.txt`. One commit per step.

**The refusals** that `gui-options` checks, each with exit code 2:

| Command line | Message |
|---|---|
| `--expect-state x` | none |
| `--screen update` or `aux-update`, no `--image` | `--screen NAME needs --image` |
| `--screen lease-take`, no `--agent` | `--screen NAME needs --agent` |
| `--screen revoked --agent x`, no `--take-lease` | `--screen NAME needs --take-lease` |
| `--screen live-edit --agent x` | `--screen live-edit needs --live-edit KEY=VALUE` |
| `--screen x` | `Unknown screen` |
| `--baud x`, `--baud 4000001`, `--settle -1` | `Invalid --baud or --settle` |
| `--agent` without `--device`, without a token, or with `--endpoint` | `--agent needs --device and --token (or DRIVELINK_AGENT_TOKEN), and no --endpoint` |
| `--out DIR --screen device`, no device | `This screen needs --endpoint or --agent; …` |
| `--out DIR --screen notice` or `update-writing` on `serial://` | `--screen NAME changes the device; use a vdev tcp:// endpoint` |
| `--out DIR --command KEY=x` | `Invalid --command value` |
| `--out DIR --command KEY=1` on `serial://` | `--command with a value arms the device; …` |
| `--out DIR --screen tune-running` on `serial://` | `--tune-runs, --identify and the … screens arm the device; …` |

The old code gives all of these: each was run on Windows while planning. The later ones come after the window has
loaded, so Qt's note on missing fonts can stand before the message: compare the last line of stderr. The last five
apply only with `--out`, and still do after the split.

## In the cloud

- [Cloud sessions](../../docs/cloud.md): `python3 tools/dev.py host build` and `host test "<filter>"` run in CI's image, and
  `python3 tools/tidy.py host/gui/...` needs it too. A script such as `scenarios.py` runs there with
  `containers.command('image-host', [...])` of `tools/validation/containers.py`, from the root of the checkout it renders.
- The comparison script, the second worktree and the images stay out of the repo (as in code_duplication/D-40). The
  PR lists each scenario as identical, only live content, or explained. In X6 the scenario `layout-action` crashed in
  the cloud on `main` too. If it still does, CI's screenshot job is its check.
- [PR 516](https://github.com/drivelinkorg/drivelink_v2/pull/516) (hw_tests T2) changes `detect_timeout` in `open()` from
  2000 to 2500 ms. If it merges first, the moved code takes its value and comment.
  [PR 503](https://github.com/drivelinkorg/drivelink_v2/pull/503) changes `tools/dup/baseline.yaml`: whoever merges second
  runs `python tools/dup.py update`.

## Gate

- A planted function above 75 in `host/gui` fails `tools/tidy.py`; it isn't pushed. CI's side of the limit was shown in Q7a.
- No Part 2, no bench run and no `ci:full` (D-75). CI's Windows jobs run the GUI's tests there once the PR is ready.

## Exit criteria

- No function above 75 in `host/gui`, and one there fails the check.
- The new tests pass on the old and on the new code, and the existing ones are unchanged.
- Every scenario renders as before, or its difference is explained in the PR.
- `CI passed` on the ready PR, Windows included.
