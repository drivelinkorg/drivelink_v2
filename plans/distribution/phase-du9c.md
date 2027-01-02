# DU9c — Firmware page: local files and restoring

The plan for phase DU9c of [Distribution](roadmap.md#du9c--local-files-and-restoring), agreed on 2027-01-02. Progress, results and the
handoff are in the PR description. It implements the rest of design §13 for a connected device, with D-11, D-14 and
[D-DU9c-1 to D-DU9c-5](decisions/DU9c.md).

**Goal:** a GUI user installs firmware files of this PC on the main and its auxes, also while a fault is latched, and restores a backup after
seeing its differences. The Firmware page is then the only way in the GUI to install firmware.

**Not in scope:** boards without a link (DU9b), installing firmware of another core version (the CLI has it), applying a configuration
that isn't a full export (the CLI has patches).

**Size:** about 4000 lines, half of them removed. Difficulty 6, importance 7.

## Steps

1. **A latched fault.** `host/update`, the CLI and the page refuse only while the device is armed, as the firmware does. The plan has a note
   about the fault.
   *Tests:* the library and the CLI on vdev, armed and in a fault.
2. **Files alone in the library.** A request can install the chosen files and nothing from a list. Until now a file for an aux alone also
   brings the newest version for the main.
   *Tests:* plan unit tests for the main, an aux and both.
3. **The tab Files.** One row for each controller, a package or a single image, read in a job through the embedded picker. The same verdict,
   steps and Install as for a version. Install needs the checkbox that trusts the source.
   *Tests:* the model; on vdev the main alone, an aux alone and both, a wrong file, a device that changes while the file is read.
4. **Restoring.** Choose a backup, see the differences, restore and save. A backup of another device needs a checkbox of its own. The device
   has to be disarmed, without a latched fault and without unsaved changes. The restart is the user's, with the button that exists.
   *Tests:* on vdev this device and another one, no differences, a file that can't be read or doesn't fit, a link that is lost.
5. **The old image dialogs** of the Device and Aux pages go, with the code for their uploads. Keep, Go back and Abort stay. The Aux page offers
   Abort for an unfinished update, and the way to the Firmware page.
   *Tests:* those of behaviour that stays move to the new way, the others go with their code.
6. **Pictures and docs.** The new states in light and dark, the READMEs, the GUI rules and design rules, design §13.
   *Tests:* `quick`.

## Gate

The affected CI jobs, without `ci:full`.

## Bench

None: no firmware file changes. Installing a file and restoring a backup on real boards join the deferred check
[gui-firmware-page](../hardware-checks/gui-firmware-page.md) for DU12.

## Exit criteria

- On vdev a file installs on both mains and on an aux alone, also in a latched fault, and never on an armed device.
- No file installs without the yes to its source, and nothing of a backup is written before its differences were shown.
- The GUI has one way to install firmware. Nothing of the two dialogs is left in the code.
- Every new state has a picture in light and dark.
