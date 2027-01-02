# DU7b — Boards in DFU in plans and the CLI

The plan for phase DU7b of [Distribution](roadmap.md#du7b--boards-in-dfu-in-plans-and-the-cli), agreed on 2027-01-02. Progress, results and
the handoff are in the PR description. It implements design §10 and §12 for the STM32 boards, with D-15, D-18, D-25, D-DU4b-7 and
[D-DU7b-1 to D-DU7b-6](decisions/DU7b.md).

**Goal:** the CLI installs on an H723 or F411 in its USB loader, recovers a blank or cut one, and gives Windows the driver that it needs.

**Not in scope:** the GUI (DU9b), the agent (DU8), public STM32 packages (DU14).

**Size:** about 1900 lines. Difficulty 6, importance 8.

## Steps

1. **`dfu` in the frame of `serial_rom`.** `look()` reads the chip, the image and the version and resets nothing. An H723 with the loader V9.1 is
   named as such. The plan is kept by the board's DFU serial from the first change until everything is checked. A failure has the codes that
   `serial_rom` uses.
   *Tests:* `test_update_dfu.cpp`: what is read of a blank, a complete and a cut board; the codes; kept and dropped plans.
2. **Plans.** `planBoard()` for a board in its USB loader. A blank one needs its image. An H723 that answers goes over DFU when it is asked for or OTA
   can't do it. An F411 aux is sent to its own USB cable.
   *Tests:* the tables of cases in `test_update_cable.cpp` and `test_update_plan.cpp`.
3. **The Windows driver step.** Windows' own WinUSB driver, assigned to one board by its serial, with no package or certificate of ours. An
   elevated `drivelink-cli` does only that, and the library then opens the board to see whether it worked.
   *Tests:* a fake driver that is needed, declined or fails. On Windows, that the node of `winusb.inf` is found, which changes nothing.
4. **CLI.** `firmware find` with image, version and unfinished installations of a board in DFU. `firmware recover --port dfu://SERIAL`, or
   `--port dfu` for the only one. `firmware driver`. It waits 60 s for the user's buttons.
   *Tests:* step 5.
5. **The CLI on a fake ROM loader.** `drivelink-cli-test` has the fake STM32 of DU7a, whose flash lies in the test's folder.
   *Tests:* `host-firmware-dfu`: a blank board, an update, a cut and going on with the kept plan, a wrong chip, a missing driver, an H723 from its
   link on vdev, a file that has to be named again.
6. **Docs:** READMEs, design §10 and §12, notes for DU8, DU9b and DU12.
   *Tests:* `quick`.

## Gate

The affected CI jobs on Windows and Linux. No `ci:full`: the packages get no new dependency.

## Bench

At the end, in the same session, on the bare H723 and F411 over USB, no motor or driver supply (D-DU7b-3):

- B0. Remove the assigned driver of one board. `firmware find` says that it has none, and the driver step gives it one.
- B1. `firmware recover` of each board.
- B2. `firmware install --cable` of the H723 from its running firmware.

DU12 keeps a PC that never had ST's software, a standard Windows account, and DFU on Ubuntu. No firmware file changes.

## Exit criteria

- Each failure of the steps above has a test that passes on Windows and Linux.
- The CLI goes on with a kept plan after a cut, on both chips.
- On the bench a board without a driver gets one, and both boards run the build that the CLI wrote.
