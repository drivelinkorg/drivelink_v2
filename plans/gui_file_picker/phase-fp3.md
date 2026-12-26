# FP3 — Firmware and aux images, rollout

Move the firmware and aux controller image choosers, the last two native
dialogs, to the shared picker, read and check the images off the GUI thread,
and drop Qt Quick Dialogs from the packages. The user was away for this phase
and delegated its decisions to the agent ("you are allowed to make the
decisions without asking me", 2026-12-26). D-12 and D-13 extend the design.
At the user's choice the branch is stacked on FP2's, whose PR was not merged.

## Steps

1. **Image reads.** `inspectImage` and `inspectAuxImage` start a `FileJobs`
   read and return a `reading` view; the checked view follows as a signal on
   the GUI thread. One image is read at a time, a new read or a cancel drops
   the earlier one, and completion checks the connection, the boot, the entry
   gate and the aux target again (D-13). Tests: `gui-backend`
   (`imageInspection`, the OTA cases), `gui-aux-update`.
2. **Shell.** Two `FileRequest`s replace the native dialogs. The image review
   stays under the picker for Choose another; the entry gates also apply to a
   replacement (D-12). `setImagePickerOpen` follows the two requests. Tests:
   `gui-backend` (`otaDialogInShell`, `firmwarePickerInShell`),
   `gui-aux-update` (`pageAndDialogInShell`, `unfinishedInShell`).
3. **Packages.** Remove the Dialogs import and the dependencies that are then
   unused: `qml6-module-qtquick-dialogs` and `qml6-module-qtcore` from the
   `.deb`, the former from `setup_linux.sh`, and the Dialogs, FolderListModel
   and (if no staged file needs it) QmlCore parts of the installer's notices.
   Tests: `gen` (QML packages, notices), the package jobs.
4. **Installed picker.** The app's image screens choose their file through the
   picker, and new screens `update-picker` and `aux-update-picker` show it.
   `installed_gui_smoke.py` renders them with `--vdev`, and the Windows package
   job runs it on the installer it built. Tests: the two package jobs.
5. **Docs.** GUI README, design and GUI rules, and the affected tool docs.

## Choices

- **Requests.** Settings keys `firmware-image` and `aux-image`; filters
  `*.bin` and All files, as before. The context is the device, and for an aux
  the device and its row key.
- **Reading.** The review opens at once with the file's name and "Reading the
  image…". Cancel or Escape (outside the picker, where it is also DISARM)
  drops the read. A lost link, a disconnect or a reboot closes a review that
  is still reading.
- **Refused on completion.** The review stays and says why (armed, another
  connection, the aux is gone, an update began). The image is not kept, so
  Install can't start it; the user chooses again.
- **Arming.** The picker blocks ARM until it closes, as before. ARM is
  available again while an image is read, so completion checks the arm state.
- **Choose another** is now disabled with the reason while its entry gate is
  closed. Before, it opened the native dialog also while armed.
- **Not changed:** DISARM, Escape routing, the ARM inhibit, the image checks,
  the update workflows and the wire.

## Gate and exit

Affected host, GUI and package jobs on Windows and Linux; vdev cases for open,
replace, cancel, stale context, blocked ARM, a clicked DISARM and an active
update that Escape leaves running. The installed Windows and Ubuntu packages
choose an image in the picker. No `ci:full` and no bench.

`git grep "QtQuick.Dialogs" -- host/gui` finds nothing, and no package names an
unused module.

Estimated 800–1,400 changed lines; difficulty 7, importance 10.
