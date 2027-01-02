# DU5 — Updating devices of older versions

The plan for phase DU5 of [Distribution](roadmap.md#du5--updating-devices-of-older-versions), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements design §9, with D-1, D-40, D-42 and D-52 to D-55.

**Goal:** the CLI updates a device on core v12 (v0.2.0 to v0.3.2) over OTA, every older core version from now on stays
updatable, and no OTA is confirmed automatically when it lost the saved configuration or a module.

**Not in scope:** older devices through the agent (DU8), the GUI's button on the mismatch card (DU9a), a backup of an older
device's configuration (design §9), any change to a firmware or to the wire.

**Size:** about 2600 lines. Difficulty 7, importance 9.

## Steps

1. **Version table and recorded frames.** One table in `libdrivelink` with what differs for each older core version: GET_INFO,
   OTA STATUS, the error bodies, the operations it has, its diag version and the identity it doesn't report. v12 sends `OtaBackend`
   errors without a body, which the audit doesn't list. The frames come from the released v0.3.2 in QEMU.
   *Tests:* each recorded frame, wrong lengths; a test fails when the core version is raised and the old one isn't in the table.
2. **Update mode in the session.** The caller opts in. `Client::info()` settles the version, again after each reboot. One check before
   anything is sent allows GET_INFO, OTA, DISARM, REBOOT and, where the version has it, REBOOT_TO_LOADER. DISARM needs no `info()`.
   *Tests:* a scripted v12 device: each allowed operation, everything else refused with ARM first, the change of version in an update.
3. **Holding back the confirm** (D-42), in the library for every OTA: an invalid layout, a lost layout, a module that fails and ran
   before. The GUI shows the reason in the dialog it has.
   *Tests:* each reason; a layout saved and never loaded by a restart; a module that had already failed.
4. **CLI.** The commands of D-52, the warning of D-55, "update DriveLink first" for a newer device.
   *Tests:* `cli_replay.py`.
5. **vdev** (D-53). `--core-version 12`, and an option that makes an uploaded image unable to read the saved layout.
   *Tests:* the translation against the recorded frames; on vdev an update, confirm, rollback, and a downgrade that stays unconfirmed.
6. **QEMU.** The test `older` in `tools/qemu_s3.py`, with the pinned v0.3.2 package (D-54) and a 16 MB flash.
   *Tests:* update, confirm, rollback; a BNO055 and changed motor parameters saved by v0.3.2. If v0.3.2 can't run these modules in
   QEMU, that case becomes a native test with a configuration that v0.3.2 saved, and the PR says so.
7. **Docs and rules.** The rule of D-1 in `protocol/CLAUDE.md` and `core.md`, then `ota.md`, the READMEs, design §9, the download rule of D-54 and
   the deferred check.

## Gate

- The affected jobs, without `ci:full`. The PR names what the QEMU test adds to the CI time.

## Bench

None: no firmware file changes. Updating a real board from v0.3.2 is deferred to DU12 (D-25) as a file in
[hardware-checks](../hardware-checks/README.md).

## Exit criteria

- On vdev as v12 and in QEMU with the real v0.3.2: update, confirm and rollback.
- Everything outside update mode is refused, ARM first of all.
- A downgrade on vdev that drops the layout stays unconfirmed, also when the layout was never loaded by a restart.
- A module that ran before the update and fails after it holds back the confirm. One that had already failed doesn't.
