# DU9a — Firmware page: versions, updates, backup

The plan for phase DU9a of [Distribution](roadmap.md#du9a--versions-and-updates), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements design §13 without local files and restoring, with D-13, D-14 and
[D-DU9a-1 to D-DU9a-6](decisions/DU9a.md).

**Goal:** a GUI user sees the published versions and what each one means for the connected board, and installs the main and its auxes as
one set, with a backup made first. It also works for a device of v0.2.0 to v0.3.2, which the GUI can't open otherwise.

**Not in scope:** local files, restoring a backup and the removal of the old image dialogs (DU9c), boards in a loader, new boards and
recovery (DU9b), installing firmware of another core version (the CLI has it).

**Size:** about 3700 lines. Difficulty 7, importance 9.

## Steps

1. **Link hand-over.** `LocalConnection` reads the auxes on its open session, checks that the device is disarmed and that no other client
   holds the lease, disconnects, and connects again after the installation, also after a failed one.
   *Tests:* on vdev, with a lost device and with another lease holder.
2. **Page model.** `backend/firmware_updater.*` runs the library's `Updater` in a job behind an interface that tests replace, as `AppUpdater`
   does: list, verdicts, download, installation, abort, result.
   *Tests:* unit tests with a stand-in.
3. **Page and dialog.** `FirmwarePage.qml`, `FirmwareDialog.qml` on the shared update dialog, and the item in the navigation rail. Closing the
   window, ARM and updates of DriveLink itself are blocked during an installation.
   *Tests:* the page in the shell.
4. **Ways in.** The mismatch card, which opens the page in update mode; buttons on the Device and Aux pages; the command that restarts an
   agent of another version, with a copy button.
5. **After a confirm that was held back.** Keep or Go back, then the way to Auto-assign all in Layout. The page says that a BNO055 needs its bus
   set by hand.
6. **Tests on vdev.** Both mains with auxes, and an older device. Planning and installing are the real code; only the list and the download are
   replaced. Pictures of every state, light and dark.
7. **Docs.** The READMEs, the GUI rules and design rules, design §13.

## Gate

The affected CI jobs, without `ci:full`.

## Bench

None: no firmware file changes. Installing from the page on a real ESP32-S3 and H723 is deferred to DU12 as a file in
[hardware-checks](../hardware-checks/README.md).

## Exit criteria

- On vdev the page updates both mains with their auxes, and an older device from the mismatch card, and the GUI is connected again afterwards.
- No installation starts while the device is armed or another client holds the lease, and nothing arms while one runs.
- Every state has a picture in light and dark.
- The Main channel's live list shows in the built app. The Release channel has no list before the next release, and the page says so.
