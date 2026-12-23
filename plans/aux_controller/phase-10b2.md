# Phase 10b2 — Aux updates in the GUI

The GUI updates an aux controller's firmware: a new **Aux controllers** page
with an update card, and an update dialog over 10b1's `auxUpdate()`. The rest
of the page (status, settings, channels) is Phase 10b3. No wire, firmware or
library API change. Design: [design.md](design.md) §8. Decisions: D-41 to D-43
in [decisions.md](decisions.md). Agreed with the user on 2026-12-22.

## Starting

- The branch is `aux_controller-phase-10b2`, based on
  `aux_controller-phase-10b1`
  ([#353](https://github.com/drivelinkorg/drivelink_v2/pull/353), whose bench
  part is open). The PR targets that branch and moves to `main` once 10b1
  merges (D-43). When 10b1 changes on the bench, merge it into this branch.
- Read: [aux-update.md](../../docs/protocol/aux-update.md), the
  [GUI README](../../host/gui/README.md), `host/gui/CLAUDE.md`,
  `drivelink/aux_update.hpp`, and the OTA dialog's sources, which this follows
  (`connection_ota.cpp`, `ota_model.*`, `OtaDialog.qml`).

## Behaviour

- **Page.** A nav item after Monitor, shown only when the running layout has an
  aux node. A node is a type with a bus attachment in the planning catalogue,
  the rule Layout's board choice uses, not a type name.
- **Card.** One row per aux: its label, its active conditions and **Update…**.
- **Dialog.** Choose: file, size, version, target (MCU, board, link), SHA-256;
  what is wrong with the image; the version-mismatch checkbox, which says that
  ARM stays blocked. Running: steps (reach the bootloader, erase, write, verify,
  start), progress, Abort. Ended: the outcome, what to do next, **Try again**
  with the same image.
- **Unfinished update.** STATUS is read at connect, after a boot and when an
  update ends, and every 2 s while an update this window didn't start is active.
  The card shows its progress with **Continue…** (only the image with the same
  SHA-256) and **Abort**.
- **Blocking.** An active update, ours or not, blocks ARM, configuration
  changes, reboots and the main's firmware update, each with the reason. Aux
  updates follow the agent's lease rule for exclusive operations.
- **Close.** Disconnect and quit warn, then abort: the aux waits in its
  bootloader, and the same image goes on later.
- Esc sends DISARM and closes the image choice; it never aborts an update.

## Steps

Commit at the end of each step (`aux_controller 10b2: <what>`).

1. **Model.** `aux_update_model.*`: the image choice, the running and ended
   dialog and the card's rows, pure. Tests: every state and error, the version
   and SHA-256 checks, continue against another image.
2. **Connection.** `connection_aux_update.cpp`: STATUS reads, run, continue, abort,
   blocking, close. Tests on vdev: a full update; refusals; abort and try
   again; an unfinished update continued and aborted; disconnect mid-way.
3. **QML.** A shared `UpdateDialog.qml` base with the frame, headline, steps,
   progress and note; `OtaDialog.qml` moved onto it unchanged in behaviour;
   `AuxUpdateDialog.qml`; `AuxPage.qml`; the nav item and the disconnect
   warning. Tests: the dialog and page in the real shell, DISARM and Esc.
4. **Screenshots.** Scenarios for the page, the choice, writing, a failure and
   an unfinished update.
5. **Docs.** GUI README, `CLAUDE.md`, `design.md`, `design-figma.md`.

## Gate

The affected set. The new scenarios run once locally on Windows. No `ci:full`
and no bench part.

## Exit criteria

- On vdev the GUI updates an aux, aborts and continues an update, and continues
  or aborts one that another host left.
- ARM can't be sent while an update is active, and DISARM stays reachable.
- The main's update dialog behaves as before.
