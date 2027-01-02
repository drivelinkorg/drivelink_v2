# DU10a — App updates on Windows, and the shared parts

The plan for phase DU10a of [Distribution](roadmap.md#du10a--windows-and-the-shared-parts), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements design §14 for Windows, with D-7, D-24 and
[D-DU10a-1 to D-DU10a-8](decisions/DU10a.md).

**Goal:** a Windows user is told about a newer DriveLink, installs it with two clicks, and can go back to the version before, also when
the new one doesn't start.

**Not in scope:** Ubuntu (DU10b), winget and signing (DU11), the Firmware page (DU9a), a list of all app versions.

**Size:** about 3000 lines. Difficulty 7, importance 9.

## Steps

1. **Setup.** `drivelink.iss` and `package_win.py`. It checks for an open window and for programs in use before it changes anything. Before it
   copies files it keeps its own setup and the one it replaces, and makes the Start menu entry that goes back, so that an interrupted
   installation has a way out. A list of files in each version tells which ones only the replaced version had; nothing else is removed.
   It can start the app again as the user who started the update.
   *Tests:* the tool tests, and real installations with small setups: a refusal, an update, going back, an interruption.
2. **Library.** `host/update/`, without Qt: the newest version of a channel for this system, whether this copy was installed and for whom, the version
   that was left, what an update did. It holds the checked setup open so that nobody can change it, starts it, and reports success only when the
   setup really runs, so that the app stays open after a declined administrator prompt.
   *Tests:* unit tests; a local server with a signed test index and a stand-in for the setup.
3. **CLI.** `app check`, `app update`, `app rollback`, with `--json` and `--yes`, as DU4b settles the conventions.
   *Tests:* a CLI test without a network; the installed CLI in step 6.
4. **Settings file.** A format number, and the copy of D-DU10a-7, before anything reads the file.
   *Tests:* another version, a newer format with and without a copy, tokens, a read-only file.
5. **GUI.** The card, the mark and the toast, the check at start and once a day on a thread of its own, automatic download, and at the next start what the update did.
   Installing is refused while a device is armed or an update runs. A development build never checks by itself.
   *Tests:* QtTest with a stand-in for the library, the page in the shell, screenshots of each state, light and dark.
6. **End to end in CI.** In the job of the Windows package: a setup of an older version, its update to the build of the PR through a signed test index, going back, an interrupted
   installation, settings kept, an all-users installation.
7. **Docs and packages.** READMEs, `docs/development.md`, the host rules, design §14. libcurl in the Debian packages and the notices, unless DU4b has brought them.

## Gate

- `ci:full`: the packages change on every architecture.
- By hand with the user: the administrator prompt, declined and accepted (D-DU10a-8).

## Bench

None: no firmware file changes.

## Exit criteria

- The Windows package job updates an older installation to the PR's build and goes back, with the settings kept.
- After an installation that was killed half way, the Start menu entry gives a working version.
- No setup closes a running DriveLink.
- The Main channel's live index gives the right answer in the built app. The Release channel has no index before the next release.
