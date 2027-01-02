# DU10b — App updates on Ubuntu

The plan for phase DU10b of [Distribution](roadmap.md#du10b--ubuntu), agreed on 2027-01-02. Progress, results and the handoff are in
the PR description. It implements design §14 for Ubuntu, with D-7, D-8, D-24, D-32 and [D-DU10b-1 to D-DU10b-7](decisions/DU10b.md).

**Goal:** an Ubuntu user is told about a newer DriveLink, installs it after the administrator's password, can change between Release and
Main, and can go back to the version before.

**Not in scope:** the graphical password prompt on a desktop (DU12), copies of older packages on the PC, other Linux systems (D-4).

**Size:** about 2500 lines. Difficulty 7, importance 7.

**Checked before the plan,** in containers of Ubuntu 24.04 (polkit 124, apt 2.8.4) and 26.04 (polkit 127, apt 3.2.1): pkexec passes standard input
on, clears the environment with the proxy, and picks the action by the first argument. An apt preference with priority -1 for one version
blocks that version only, and a file that is named explicitly installs all the same.

## Steps

1. **Index format 1.1.** Each version lists its ROS packages with address, size and SHA-256. The schema, `channel_index.py`, `channel_write.py`,
   `channel_github.py`, the reader in `host/update/` and the vectors.
   *Tests:* the tool tests; both readers on all vectors; a reader of 1.0 accepts 1.1.
2. **Helper.** `drivelink-update-helper` in the package `drivelink-cli`, with a polkit action for each of its commands, `install VERSION` and
   `source CHANNEL`. It reads the index and the files from standard input, keeps the last sequence of each channel for itself, and installs all
   DriveLink packages that are there in one apt run. It removes no package, never restarts the agent, and goes on when its caller ends. It
   changes `drivelink.sources` only when that file has nothing but DriveLink's source. The program that is shipped has no option for tests: a second one,
   never packaged, takes the keys of a test.
   *Tests:* unit tests of each refusal: signature, old index, changed or missing file, a package that isn't ours, arguments, a foreign source file.
3. **Library.** The Ubuntu part of `app_update`: the installed packages, the version before, which `postinst` records, the call of the helper and its result.
   *Tests:* unit tests with a stand-in for the helper.
4. **CLI.** `app check`, `app update` and `app rollback` on Ubuntu, and `app source`.
   *Tests:* a CLI test without a network; the installed CLI in step 6.
5. **GUI.** The card, the daily check and the notice on Ubuntu, the button for the source, the texts, the restart after an installation, and the note about a
   running agent.
   *Tests:* QtTest with a stand-in for the library, screenshots, light and dark.
6. **Packages and CI.** The helper, its actions, the keys and `postinst` in the package. An end-to-end test in clean containers of both releases, with a
   signed test index.
7. **Docs.** READMEs, design §5 and §14, the deferred check.

## Gate

- `ci:full`: the packages change on every architecture.
- In containers of both releases: update, Main to Release, an older version, going back with its block, adding the source, every refusal, and
  the text password prompt, accepted and declined.

## Bench

None: no firmware file changes. Deferred to DU12: the graphical password prompt.

## Exit criteria

- Every case of the gate passes on both releases.
- The built app reads the live Main index on Ubuntu.
