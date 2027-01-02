# DU6 — Cable flashing of the ESP32-S3

The plan for phase DU6 of [Distribution](roadmap.md#du6--cable-flashing-of-the-esp32-s3), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements design §10 for `serial_rom`, with D-9, D-33, D-DU4b-7 and
[D-DU6-1 to D-DU6-8](decisions/DU6.md).

**Goal:** the CLI installs and recovers an ESP32-S3, main or aux, over a serial port: a blank board, a board whose firmware is broken, and a
device that OTA can't update. A flash that was cut can be run again until it is complete.

**Not in scope:** flashing through the agent (DU8), the Firmware page (DU9b), the STM32 boards (DU7), automatic reset over the S3's native
USB port, and any change to a firmware or to the wire.

**Size:** about 3500 lines without the vendored files. Difficulty 7, importance 9.

## Steps

1. **The library.** esp-serial-flasher 2.2.0 in `vendor/`, only the files that the S3 over a serial port needs: no eFuse source and no stub. Notices in
   both lists.
   *Tests:* one that fails when a program contains code that can burn an eFuse.
2. **Our port** for Windows and Linux. It is the only code that moves DTR and RTS, and only for a reset that was asked for. TCP, for QEMU and the
   fake loader, only through a setting that no shipped program has.
   *Tests:* time limits, a port that goes away, a port in use.
3. **The method `serial_rom`.** Identify: chip, MAC, flash size, PSRAM, security state, and the descriptor of the installed app. Refuse another
   chip, too little flash, the wrong PSRAM, and a board with secure boot or flash encryption. Write the parts that differ, the app first and
   `ota_data` last, each checked by its MD5. Full erase as a choice. Then a main has to answer with the build ID.
   *Tests:* the suite of every method, and step 6.
4. **Plans.** A board without a link, the cable for an answering device that OTA can't update or on request, the user's step for an S3 aux. An
   interrupted plan is kept by MAC and offered again.
   *Tests:* the table of cases; a kept plan that is damaged, old or of another board.
5. **CLI.** `firmware find --port`, `firmware recover --port` with `--image`, `--version`, `--file`, `--erase-all` and `--board`, and `firmware install
   --cable`.
   *Tests:* with the fake loader, text and JSON.
6. **A fake ROM loader** in Python, which speaks the serial protocol over TCP on Windows and Linux.
   *Tests:* blank board, update, skipped parts, wrong chip, a secured chip, a wrong MD5, a lost port, a cancel in each part, a board without the
   reset circuit.
7. **QEMU.** Cases in `tools/qemu_s3.py`: blank flash, settings kept, full erase, a cut in each part. A change to the flashing code runs the job too.
   *Tests:* `test_qemu_s3.py`, then the job itself.
8. **Docs.** READMEs, `docs/qemu.md`, design §10 and §12, notes for DU7, DU8, DU9b and DU12, the deferred checks.
   *Tests:* `quick`.

## Gate

`ci:full`: the packages get a new library on every architecture. The PR names what the new tests add to the CI time, against the 3 min of design §15.

## Bench

In this session, once CI is green (D-DU6-4), on the bare main S3 over COM3, with the bench lock held:

- **B0.** `hil.py status`, the supplies off, the build and the configuration that are on the board noted and saved.
- **B1.** `firmware find --port` names the chip, the MAC of the inventory, 16 MB and the PSRAM. Without `--port` nothing resets.
- **B2.** An install with the settings kept, three times. The saved name is still there.
- **B3.** A flash that is cancelled in the app, `find` shows the kept plan, and `recover` completes it.
- **B4.** A full erase and an install. The board starts with the factory settings.
- **B5.** The firmware and the configuration from before, and `hil.py status`.

Deferred to DU12 as files in [hardware-checks](../hardware-checks/README.md): the S3 aux, a real port on Ubuntu, and a board without the reset circuit.

## Exit criteria

- In QEMU: a blank flash boots, settings are kept, a full erase gives the factory settings, a cut in each part is repaired.
- Another chip, a secured one and one with too little flash are refused before anything is written.
- No command resets a board unless the user asked for it, and `recover` without `--yes` touches nothing.
- No program of ours contains code that can burn an eFuse.
- B0 to B5 pass.
