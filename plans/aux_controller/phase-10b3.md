# Phase 10b3 — The GUI's Aux controllers page

The rest of the page 10b2 started: each aux controller's live status, its
settings and its channels. No wire, firmware or library change. Design:
[design.md](design.md) §8. Decisions: D-41 and D-51 to D-55 in
[decisions.md](decisions.md). Agreed with the user on 2026-12-22.

## Starting

- The branch is `aux_controller-phase-10b3`, based on
  `aux_controller-phase-10b2`
  ([#354](https://github.com/drivelinkorg/drivelink_v2/pull/354)). The PR
  targets that branch and moves to `main` once 10b1 and 10b2 have merged (D-55).
- Read: the [GUI README](../../host/gui/README.md), `host/gui/CLAUDE.md`, the
  Layout page's sources (`connection_layout.cpp`, `connection_live.cpp`,
  `connection_hardware.cpp`, `LayoutPage.qml`) and
  [link.aux](../../docs/protocol/types/link.aux.md).

## Behaviour

- **Page.** Shown when the running or the pending layout has an aux node. A list
  on the left holds each aux with its active conditions; the detail on the right
  belongs to the selected one. The page has its own selection: Layout's stays,
  with its param filter and its open custom panel.
- **Status, live.** Link state, what the aux runs, version and build, MCU, board,
  transport, lost cycles, reply age, resets, the watchdog timeout, and the last
  refusal in words. Read through the one live subscription group Layout uses,
  held only while either page is shown. A staged aux says that it starts after
  Save and reboot.
- **Settings.** The bus wiring and the node's params in Layout's rows, with
  Layout's locks, staging and lease rules. Layout keeps showing them.
- **Board.** The board choice moves here from Layout. "Use reported board"
  declares the board of the aux's HELLO when its ID and table hash match a board
  that fits the bus; nothing is declared by itself. Layout's hint about a missing
  board gets a button that opens this page on that node.
- **Channels.** The instances wired to the node, from both layouts, with their
  health and active conditions. Each opens in Layout.
- The update dialog and the unfinished update stay as 10b2 made them. A staged
  aux has no Update.

## Steps

Commit at the end of each step (`aux_controller 10b3: <what>`).

1. **Model.** `aux_status_model.*`, pure: the status rows, the refusal text, the
   reported board, the channels, staged auxes in the list. Tests: every link
   state, before HELLO, each refusal kind, unknown boards and wrong hashes,
   channels of both layouts.
2. **Connection.** The page's selection, the live group for either page, the
   node's param table, the board choice by node. Tests on vdev: live values;
   the slot released on leaving the page; two auxes; a staged aux and its board;
   a setting staged, and locked while armed; Layout's selection kept.
3. **QML.** The page; one param row component shared with Layout; the board
   control moved and Layout's button. Tests in the real shell: the page, the jump
   both ways, Esc and DISARM with an open edit.
4. **Screenshots.** Scenarios for the running page, a staged aux and an aux in
   its bootloader.
5. **Docs.** GUI README, `CLAUDE.md` (the `link.aux` exception), `design.md`,
   `design-figma.md`.

## Gate

The affected set. The new scenarios run once locally on Windows. No `ci:full`
and no bench part.

## Exit criteria

- On vdev the page shows a running aux's live status, edits and stages its
  settings, sets the board of an aux that is only staged, and opens its channels
  in Layout.
- The live group's slot is free again after the page is left.
- Layout and the update flow otherwise behave as before.
