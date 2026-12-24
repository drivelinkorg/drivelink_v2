# P1 — Levels, `auto` and the generator

The plan for phase P1 of [Pin drive](roadmap.md#p1--levels-auto-and-the-generator),
agreed on 2026-12-23 with the orchestrating session (D-25). Progress, results
and the handoff are in the PR description. It implements design §2 to §4.

**Goal:** the drive levels of each MCU as `hwcaps` data, one function that
turns a setting into a fixed level, and the YAML key that gives a pin its
setting. No module type uses the key yet, so no descriptor changes and no pin
behaves differently.

**Not in scope:** any driver or module change (P2, P3), refusing an output pin
without the key (P3), and drive tables on the generated board pages.

## Facts checked

| Fact | Source |
|---|---|
| H723: 12, 60, 85 and 100 MHz at 50 pF. Note 4, "Compensation system enabled", is on levels `10` and `11` | DS13313 Rev 5, table 54, pages 131 and 132 |
| F411: 4 and 25 MHz at 50 pF, 50 MHz at 40 pF, 100 MHz at 30 pF. Note 4, the compensation cell, is on levels `10` and `11` | DS10314 Rev 8, table 55, pages 102 and 103 |
| F411 PC13 to PC15: 2 MHz at 30 pF | DS10314 Rev 8, page 47 |
| H723 PC13 to PC15: the datasheet gives only 3 mA (table 53). The manual limits "PC13 and PC15" to 2 MHz at 30 pF, one output at a time. All three get the limit here | RM0468 Rev 3, page 246 |
| ESP32-S3: values 0 to 3 are about 5, 10, 20 and 40 mA. GPIO17 and GPIO18 have 1 and 2 swapped, which the IDF call handles | ESP32-S3 TRM v1.8, pages 494 and 515; IDF 5.5.2 `gpio_ll.h` |

## Steps

1. **Level tables.** `drive:` becomes a required key of
   `hwcaps/defs/mcus/*.yaml`: `default`, `open_drain`, `levels` (`register`,
   `rated_mhz`, `load_pf`, `current_ma`, `compensation`) and `pins` (`default`,
   `max`). `tools/hwcaps` checks it and emits it as `Mcu::drive`. The level
   names and numbers are one tuple in `tools/genlib`, which both generators
   use. `register` is one byte in the form the chip's GPIO driver takes; how a
   chip with two controls packs it is that driver's business.
   Every board hash changes, `kOtaFixtureHwcapsHash` with them.
   *Tests:* the three tables' values, every refusal, a drive value that
   changes the hash.
2. **`resolveDrive()`** in the new `hwcaps/drive.hpp` and `src/drive.cpp`. It
   takes the MCU, the pin, its function, the setting and the real SPI clock (0:
   unknown), and returns the level's entry, or nullptr when the chip or the
   pin lacks it (D-16).
   - `open_drain` applies to the `gpio_open_drain` function only. I2C pins
     are open drain too, but stay at `medium`.
   - A pin's limit also caps what the clock asks of `auto`.

   *Tests:* every clock boundary of design §4 and 1 Hz above it, `auto` on
   every pin of every MCU against today's level, both I2C functions on both
   STM32s by name, the S3 ignoring the clock, a synthetic chip with a missing
   level, a limited pin and no ratings, an explicit setting above a limit, and
   values outside the enum.
3. **The `drive: <id>` key** in `tools/gen`: a pin item expands into itself and
   the enum param `<pin>.drive`. `PinNeed` gets `drive_param_id` and the
   planning catalogue a `drive` id, both only for a pin that has the key.
   *Tests:* the expansion, its refusals (an input function, no pin, a bad or
   used id, a name collision), a fixture type compiled by `native`, its enum
   against `hwcaps::DriveLevel`, and unchanged real descriptors.
4. **Docs and sizes:** the hwcaps, `tools/hwcaps`, `tools/gen` and
   `tools/genlib` READMEs, `definitions.md`, design §9, and notes for P2 and P3
   in the roadmap. The PR records both F411 bootloader images before and after
   against 32 KB; over that, stop and report.

## Gate

The affected checks. No `ci:full`, no bench run.

## Exit criteria

- The generated descriptors, `planning.json` and `docs/protocol/types/` are
  unchanged.
- `auto` gives today's level on every pin at a real clock up to half that
  level's rating.
- Both F411 bootloaders fit 32 KB.
