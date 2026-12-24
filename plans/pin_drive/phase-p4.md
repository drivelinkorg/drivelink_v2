# P4 — Host library and GUI

The plan for phase P4 of [Pin drive](roadmap.md#p4--host-library-and-gui), agreed on
2026-12-23 with the orchestrating session (D-25). Progress, results and the
handoff are in the PR description. It implements design §8.

**Goal:** the host says which drive levels a pin has, what they are rated for and what `auto`
picks, and the GUI shows a pin's drive beside the pin.

**Not in scope:** firmware and the wire, all hardware checks (P5), Figma, and the drive
level in Auto-assign: the firmware refuses a pin that lacks its set level, and no pin of
today's boards can hit that.

## What the GUI shows

| Row | Shown |
|---|---|
| An output pin | The pin box and a smaller box with its drive |
| A link role of an aux (`miso.drive`, …) | A row of its own, only for the transport of the wired bus. On a bus that takes either: the chosen board's transport, or every role without a board |
| The list of a drive box | The levels the running and the staged pin both have, each with its rating or current. Without an aux board: the plain names |
| The note | The level's rating or current and what `auto` picks, for the pin the row shows and the running clock. An SPI pin with no known clock says so |
| The warning (D-17) | A level rated below the real clock, only for the functions whose `auto` follows the SPI clock. It stays visible over "Applied", "Pending" and "Locked" |
| A restart notice | Near an aux's drive settings: a change restarts its link, and a servo held by `hold_park` gets no pulses until the link is back. `nrst.drive`, a pin of the main, doesn't |
| `DriveNotApplied` | In plain words beside the aux's settings |

A change to the pin or to its drive counts as a change of the row. In a narrow row the note
goes on a second line, only when the row has drive information.

## Steps

1. **Metadata.** `planning.yaml` names the function of each link role setting and the
   real-clock signal of a bus, and `planning.json` (still version 2) carries them with the
   pins' `drive` ids. The parser requires the id on an output pin and refuses it on an input.
   *Tests:* the generator's and the parser's good and refused cases; unchanged hashes.
2. **Library.** For a board, pin, function and clock: the levels the pin has, what `auto`
   picks (`hwcaps::resolveDrive()`), and whether a level is rated below the clock.
   *Tests:* H723, F411 and ESP32-S3 pins; a clock at, below and above each rating; 0 and
   none; the link roles' pins; PC13's limit; no pin; an I2C and a GPIO pin with a running
   clock; no warning on the ESP32-S3.
3. **GUI backend.** The rows, the clock and the roles as above. An aux's live group also
   samples its bus's clock.
   *Tests:* on built snapshots, the notes and the warning with a clock below and above a
   rating, 0, none and of an older boot, a removed bus and a rewired aux; the live plan
   with the bus's clock, without room for it and with a bus that doesn't run; on vdev, a
   servo pin's drive and an aux's role, set, read back and refused while armed.
4. **GUI pages.** `DLParamRow`, `ParamRow`, both pages and the gallery.
   *Tests:* sending, locks, the note's order and the warning, in `tst_layout.qml`.
5. **Docs:** the GUI, library and `config_yaml` READMEs, definitions.md, design-figma.md, and
   P5's scope with every check that P1 to P3 left to it.

## Gate

The affected checks once before the review (D-26), without `ci:full`. Both pages are looked at
in both themes. vdev has no `bus.spi`, so a live clock from a real bus isn't tested here: P5
checks it.

## Exit criteria

- Every output pin's drive is shown with its pin, and every link role of the wired
  transport has its row.
- The host's `auto` is the firmware's, from the same function and the same clock.
- A device that doesn't match the catalogue shows its settings as before.
