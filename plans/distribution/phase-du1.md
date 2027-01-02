# DU1 — Trials

[Roadmap](roadmap.md#du1--trials) · Design [§3](design.md#3-versions), [§9](design.md#9-older-core-versions),
[§10](design.md#10-cable-flashing), [§14](design.md#14-app-updates) · Decisions D-18, D-21, D-40 and D-41 ·
Audit F-4, F-5, F-31.

The result is `trials.md`: for each question an answer with its evidence, or why it stays open and which phase takes it. The
design changes where a result asks for it. No product code changes.

**Two parts.** Part 1 needs no board. Part 2 runs on the bench PC with `/bench-run`.

**Trial code** is never merged. It is on the branch `distribution-du1-trial-code`, which the user can delete once DU5 and DU6 have
merged, because both can reuse parts of it. The steps of Part 2 in detail are in [trials.md](trials.md#part-2).

## Part 1: steps

1. **Order of versions.** The forms of design §3 in dpkg, in Inno Setup (small installers with an `AppId` of their own) and in
   winget: last release, Main builds with a growing count, next release, other builds.
2. **S3 by cable, in QEMU.** esp-serial-flasher 2.2.0 writes the parts of a current image into the pinned QEMU, started in
   download mode. Then the result boots and answers. Also: what the ROM loader reports there, and what QEMU can't show.
3. **v0.3.2 over OTA, in QEMU** (F-4). Its own CLI uploads a current image, the current CLI identifies and confirms it. Once more
   without the confirm, for the rollback.
4. **A dropped layout, on vdev** (F-5). All releases write layout format 3, as `main` does, so a throwaway vdev stands in: one slot
   writes a format that the other can't read. Does the host confirm the boot without the layout?
5. **winget, in Windows Sandbox,** with a local manifest: install v0.3.2, let a newer installer run as the app would, then
   `list` and `upgrade`; the same with a Main version; uninstall.
6. **Reading:** Microsoft Update Catalog for `0483:df11`, what Windows asks of a WinUSB driver package, winget's rules on
   unsigned installers and on development builds.
7. **Write-up:** `trials.md`, the design, notes for later phases, and the programs and steps of Part 2.

## Part 2: bench steps

Bare boards, no motor or driver supply. B0 to B2 change the drivers of this PC, so the user answers the administrator prompts,
and the session asks before B0 and before B3.

- **B0.** Export ST's DFU driver package, remove it, then connect the H723 and the F411 in DFU mode: what does Windows give
  `0483:df11`, with Windows Update on?
- **B1.** A small program assigns Windows' own WinUSB driver. libusb opens both boards and only reads: descriptors and DFU state.
- **B2.** ST's package is back, and STM32CubeProgrammer finds both boards.
- **B3.** esp-serial-flasher with a trial port for Windows writes the normal image to an ESP32-S3 over its COM port, with automatic reset.
  Afterwards the board answers with its build ID and its settings.

## Gate

The affected CI jobs, and Part 2. No `ci:full`: only documents change.

## Exit criteria

- Each question of the roadmap section has its answer, or a reason and a phase.
- The design and the scopes of DU5, DU6, DU7, DU10a and DU11 agree with the results.
- The PC has ST's driver package again, and the boards their normal firmware.
