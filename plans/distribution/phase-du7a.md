# DU7a — DFU in the update library

The plan for phase DU7a of [Distribution](roadmap.md#du7a--dfu-in-the-update-library), agreed on 2027-01-02. Progress, results and the
handoff are in the PR description. It implements design §10 for `dfu` as far as the library goes, with D-3, D-18, D-25 and
[D-DU7a-1 to D-DU7a-6](decisions/DU7a.md).

**Goal:** `host/update` recognises an H723 or an F411 in its ROM loader, writes a package, reads it back and checks that the board runs
it. Nothing in it can change option bytes.

**Not in scope** (DU7b): boards in a loader in the CLI's plans, choosing the board of a blank chip, keeping a plan after a cut, and the
Windows driver step. Until then a plan goes on sending the user to the cable.

**Size:** about 2400 lines. Difficulty 7, importance 9.

## Checked against ST's documents

AN3156 Rev 19 and AN2606 Rev 71, both of 2026:

- A write or an erase of a write-protected sector reports **no error** (AN3156, sections 3, 5.1 and 5.3). Only reading back shows it.
- A command runs at the first `GETSTATUS` after it, and a second one gives its result. An erase without an address is a mass erase.
- At most 2048 bytes for each block. An address is `(block - 2) * size + pointer`.
- The H723's first ROM loader, V9.1, describes its memory wrongly over USB (AN2606, table 144), so that text alone can't name the chip.
- The ROM loader has an ID byte in system memory: `0x1FFF76DE` holds `0xD0` on the F411, `0x1FF1E7FE` holds `0x93` on the H723. Whether
  its USB side lets the host read there is *open* until the bench run.

## Steps

1. **libusb 1.0.30.** Windows builds it as a DLL from the pinned source archive, Ubuntu uses its own package. Setup, CI, installer, Debian
   packages and the notices.
   *Tests:* the package and installer smoke tests.
2. **USB layer and DFU client.** Writes and erases only inside the chip's internal flash. No code for option bytes, mass erase or read
   unprotect. It clears an error state first, because the F411 starts in one.
   *Tests:* every request is recorded, with wrong addresses and sizes tried.
3. **A fake ROM loader** behind the USB layer, with the sectors and errors of both chips.
   *Tests:* it is what the others use.
4. **Chip check** from the layout text and the ROM's ID. What isn't clear is refused.
   *Tests:* both chips, a wrong chip, the wrong text of V9.1.
5. **The method.** H723: the loader, the rest of the app, then the app's first sector. F411: the bootloader, the app, then the record. A
   loader or bootloader that is there already isn't touched. Everything is read back.
   *Tests:* a blank board, an update, a cut in each sector, write protection, a lost device, a cancel.
6. **Start and verify.** The H723 over its link, the F411 by the line on its USB console. When an unfinished update of the H723 replaced the
   app, it is written once more.
   *Tests:* each unfinished state of the journal, and a board that never answers.
7. **udev rules** in `drivelink-cli` for DFU and the boards' serial ports, for the user who is logged in at the PC. `firmware find` lists boards
   in DFU.
   *Tests:* `udevadm verify`, the package test.
8. **Docs:** READMEs, design §10, notes for DU6 and DU7b.
   *Tests:* `quick`.

## Gate

`ci:full`: the packages change on every architecture.

## Bench

At the end, on the bare boards over USB, no motor or driver supply:

- B0. Read the identity of both chips in their ROM loaders. Nothing is written.
- B1. One full flash of each with the new client, run by the library's test program. The user puts the F411 in DFU with its buttons.

The full list of cases stays in DU12 (D-25). No firmware file changes.

## Exit criteria

- Each failure of the steps above has a test that passes on Windows and Linux.
- A test shows that no request can reach the option bytes, a mass erase or read unprotect, whatever package comes in.
- Both real boards run the build that the new client wrote.
- The installer and the Debian packages have libusb and its notice.
