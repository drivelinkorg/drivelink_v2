# Q7a — Splits in the CLI and vdev

The plan for phase Q7a of [Static analysis](roadmap.md#q7a--splits-in-the-cli-and-vdev), agreed on
2026-12-27. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-4, D-5, D-16, D-66 and D-67.

**Goal:** no function of the CLI and vdev is above the complexity limit of 75, and the limit then
blocks for every folder whose splits are done.

**Not in scope:** the GUI (Q7e, D-66), any change to output, exit codes, message texts, the order of
requests or the timing of vdev.

**Size:** about 2,500 to 3,000 lines, mostly moved. Difficulty 4, importance 5.

## What was measured

At `6893bff6` with clang-tidy 22.1.8, the Windows build:

| Function | Complexity |
|---|---|
| CLI `run`, a chain of about 65 commands | 536 |
| CLI `main` | 145 |
| CLI `parseArguments` | 91 |
| vdev `scenario` | 108 |
| vdev `tick` | 95 |

`host/agent` and `host/config_yaml` have none. The 11 of the GUI are Q7e's.

**Commands that no CI test runs:** `ota-confirm`, `factory-reset` and `reboot-to-loader`. By a gcov run of
the CLI's tests, also `testgen-wait` on a test that still runs, and most refusals of wrong arguments.
(The plan agreed on named 15 commands. It missed the smoke scripts that `integration.py` and the HIL suite
run on vdev, which cover the other 12.)

## Steps

1. **Tests on the old code,** in a commit of their own: the CTest test `host-cli-commands` runs
   these commands against vdev and compares the messages of the refusals.
2. **CLI commands.** `run()` looks the command up in a table of name and function. One function per command,
   in files by topic in `host/cli/src/`: device and items, groups and streams, testgen, capture, OTA and
   aux. Bodies move unchanged. An unknown command is still refused after connecting.
   - Tests: `host-cli-commands`, `host-cli-replay`, `host-integration`.
3. **CLI `main` and `parseArguments`.** `main` becomes the decoding of the Windows arguments, the global
   options, the commands of an agent and the run in a session. `parseArguments` gets a function per
   `config` subcommand's options. Messages, their order and the exit codes stay.
   - Tests: the parsing contracts of `host-cli-replay`, `host-config-cli`, `host-config-plan`.
4. **vdev.** `scenario()` gets a table for the verbs that drop replies and a function for each group of the
   others. `tick()` becomes its events, status and diagnostics, in the same order and under the same lock.
   - Tests: `host-integration`, `host-model`, `host-link`.
5. **The limit blocks** (D-67). `tools/tidy.py` lists the folders that are not split yet; a function above
   the limit anywhere else fails the check. Tests: `test_tidy.py`.
6. **Docs:** `docs/development.md`, the CLI's and the tests' READMEs, design, roadmap.

A split function should end well below the limit, at about 40, so that the next command doesn't pass it.

## Gate

- One push with a planted function above 75 in `host/cli`, which `clang-tidy-host` reports and fails on,
  reverted in the next commit.
- No `ci:full` and no bench run: no firmware changes.

## Exit criteria

- No function above 75 in `host/cli`, `host/vdev`, `host/agent` and `host/config_yaml`, and one there fails CI.
- `host-cli-commands` passes on the old and on the new code.
- The recorded outputs of `host-cli-replay` are unchanged.
