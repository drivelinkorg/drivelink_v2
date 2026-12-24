# P2 — Main controllers

The plan for phase P2 of [Pin drive](roadmap.md#p2--main-controllers), agreed on
2026-12-23 with the orchestrating session (D-25). Progress, results and the
handoff are in the PR description. It implements design §3 to §5.

**Goal:** every output pin of a main controller has its `drive` setting, applied
at open and live while disarmed, on the H723 and the ESP32-S3.

**Not in scope:** the aux link and the aux types (P3), the host library and GUI
beyond a text for the new Detail (P4), and all hardware checks (P5).

## New ids

| Type | Items |
|---|---|
| `bus.spi` | `sclk.drive` 12, `mosi.drive` 13, `cs0.drive` to `cs3.drive` 14 to 17, `boot0.drive` 18; the read-only signal `actual_clock_hz` 256 |
| `bus.i2c` | `sda.drive` 7, `scl.drive` 8, `boot0.drive` 9 |
| `actuator.pwm_dir` | `pwm_pin.drive` 7, `dir_pin.drive` 8 |
| `actuator.servo_pwm` | `pwm_pin.drive` 16 |
| `link.aux` | `nrst.drive` 5 |
| Detail | `DriveUnavailable` 81 |

`bus.sim` gets neither settings nor the signal: it has no pins, and its clock is a
constant.

## Facts checked

| Fact | Source |
|---|---|
| `SYSCFG_CCCSR` (0x20): EN bit 0, CS bit 1, READY bit 8. HSLV, bit 16, is possibly destructive above 2.5 V | RM0468 Rev 3, §12.4.7, pages 536 and 537 |
| The SYSCFG registers need their APB4 clock, which is off after reset | RM0468 Rev 3, pages 452 and 3317 |
| RM0468 doesn't name the clock of the compensation cell, in §11.3.11, §12.4.7 or the clock tree | RM0468 Rev 3, pages 319, 515, 536 |
| For the H7A3 and H7B3, ST gives the order CSI clock, SYSCFG clock, EN. No wait is mentioned | RM0455, §11.3.11, read on an unofficial mirror |
| The H723 errata don't mention the cell | ES0491 Rev 9, text search |
| F411: `SYSCFG_CMPCR` (0x20), CMP_PD bit 0 enables the cell, READY bit 8; recommended for the 50 and 100 MHz speeds | RM0383, §7.1 and §7.2.7, pages 175 and 179 |
| `gpio_set_drive_capability()` is one short register write. The SPI, I2C, LEDC and MCPWM drivers and `gpio_reset_pin()` don't touch the drive | IDF 5.5.2 sources |

## Steps

1. **Plan commit**, with D-26, D-27 and the Gate. The `aux-s3` check lists `hwcaps`
   as an input.
   *Test:* a `hwcaps` change selects `aux-s3`.
2. **Platform calls.** `pin_drive::set(pin, level)` in a new header-only component,
   implemented for the STM32s, the ESP32-S3, vdev and the native tests.
   `stm32_gpio::setSpeed()` changes only OSPEEDR, and `enableCompensation()` turns
   the cell on for the H7 and the F4.
   *Tests, on the register models:* `setSpeed()` leaves the other fields and pins
   alone; the cell's enable sets only its bits, keeps HSLV and CS at 0 and can be
   repeated; `low` and `medium` don't enable it.
3. **Core.** The refusal Detail (D-16) in the layout validation and in SET, and
   the board's MCU for modules.
   *Tests, on a synthetic table:* a missing level refused live, offline, pending and at
   boot; `auto` accepted without a table; a pin's limit; a moved pin that is still
   pending.
4. **`bus.spi` and `bus.i2c`,** with the real-clock signal.
   *Tests:* `auto` gives today's level on every pin at the default clock; `auto`
   follows the real clock where it differs from `clock_hz`, up a level and back; an
   unknown real clock is 0 and gives the default; a live change; refusal while
   armed; a reopened I2C bus keeps its levels.
5. **`actuator.pwm_dir`, `actuator.servo_pwm` and `nrst`.**
   *Tests:* the level at open and live, refusal while armed, a saved layout without the
   settings.
6. **Docs:** `docs/protocol/`, the affected READMEs, adding-a-module.md,
   adding-a-target.md, design §4, §5 and §9, and notes for P3 and P5.

## Gate

The affected checks once before the review, and `ci:full`. No bench run (D-19): the PR
names the bare-board checks left to P5. The F411 bootloader images keep their size.

## Exit criteria

- With every setting at `auto`, each pin runs at the level it has today, for a real SPI
  clock up to half that level's rating.
- A level the chip or pin lacks is refused with its own Detail on every path.
- The new F411 code is in neither bootloader image.
