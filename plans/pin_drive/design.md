# Pin drive — Design

[Roadmap](roadmap.md) · [Status](status.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

Every configurable output pin of a main or aux controller gets a drive
setting: how hard and how fast the chip switches the pin. It comes from
[#333](https://github.com/drivelinkorg/drivelink_v2/issues/333), where the
SPI link between an H723 and an F411 over jumper wires lost cycles at a
faster fixed level. The default, `auto`, keeps today's level on every pin except
an SPI pin whose real clock exceeds half that level's rating (D-9, D-21).

Out of scope: input pins, pull resistors, the host UART TX, USB, flash, LEDs
and the aux driver-enable pin (D-5), MCUs DriveLink doesn't run on yet, and
measuring signal quality (D-13).

---

## 1. Where we start (`aux_controller-phase-11` at d2e123a3)

- **STM32.** `stm32_gpio::Speed` (`firmware/platforms/stm32/gpio/`) is the
  2-bit `OSPEEDR` value. Each driver passes a fixed one when it opens a pin:

  | Pins | Level | Where |
  |---|---|---|
  | SPI SCLK, MOSI, MISO, CS | medium | `bus_master/src/spi.cpp`, `spi_h7/src/master.cpp` |
  | F411 link MISO | medium | `spi_v1_slave/src/slave.cpp` |
  | I2C SDA, SCL (main and F411 link) | medium | `bus_master/src/i2c.cpp`, `i2c_v1_slave/src/slave.cpp` |
  | I2C lines during a bus recovery | low | `bus_master/src/i2c.cpp` (`setOpenDrain`) |
  | Motor and servo PWM, motor DIR, BOOT0 | medium | `tim/src/timer.cpp`, `module_adapters/src/motor_hw_stm32.cpp`, `bus_master/src/gpio.cpp` |
  | Aux reset line | low | `module_adapters/src/reset_line_stm32.cpp` |

  No call changes the level of a pin that is already open.
- **ESP32-S3.** Nothing sets the drive, so each pin keeps its reset default.
  `gpio_reset_pin()` doesn't restore it (IDF 5.5.2, `esp_driver_gpio/src/gpio.c`).
- **The I/O compensation cell** of the H723 and F411 is never enabled.
- **Definitions.** A pin is a u8 param with `gpio: true` (a main pin) or
  `aux_pin: true` (a pin of the aux) and a `function`. A `source` item already
  expands into several items in `tools/gen/model.py`.
- **hwcaps** has one table per MCU and board, built into the firmware and the
  host. DriveLink knows the aux's board from HELLO and refuses to configure it
  when the table hashes differ.
- **The aux link** is v4: HELLO, CONFIGURE, START. CONFIGURE carries channel
  pins but nothing about the link's own pins, which the aux opens at boot.

## 2. Levels (D-1)

`auto` 0, `low` 1, `medium` 2, `high` 3, `very_high` 4. Each MCU's hwcaps
table maps the four fixed levels to:

- the register value or values of its GPIO driver. A chip with separate
  strength and slew controls (RP2350) maps one level to a pair;
- the rated clock in MHz at 50 pF, or at the closest load the datasheet
  lists. It is absent where the vendor gives none (ESP32-S3);
- whether the level needs the I/O compensation cell.

The table also gives each pin's default level and any lower limit on a pin
(the STM32 backup-domain pins PC13 to PC15). A new MCU adds a table and a
driver call; no definition, host or link change.

| Level | STM32 `OSPEEDR` | H723 rated | F411 rated | ESP32-S3 drive |
|---|---|---|---|---|
| low | 00 | 12 MHz | 4 MHz | 0, about 5 mA |
| medium | 01 | 60 MHz | 25 MHz | 1, about 10 mA |
| high | 10 | 85 MHz (cell on) | 50 MHz (40 pF) | 2, about 20 mA |
| very_high | 11 | 100 MHz (cell on) | 100 MHz (30 pF) | 3, about 40 mA |

The same name isn't the same electrical strength on two chips. The host shows
the chip's own values beside the name (P4).

**A level the chip or pin lacks is refused, never rounded** (D-16). All
three MCUs of today have all four levels, and their boards reserve the limited
pins, so no module pin can hit it now. Its tests need a synthetic table.

## 3. Settings (D-3, D-4, D-7)

- **One per output pin.** The YAML pin item gets one more key, `drive: <id>`.
  The generator expands it into an enum param `<pin>.drive` with that id,
  default `auto`, `locked_while_armed`, persistent. It refuses the key on an
  input function and a missing key on an output function, so a new module
  can't forget it.
- **The aux's link pins** have no pin param, because the aux board fixes
  them. `link.aux` gets one plain setting per role: `miso.drive`, `sda.drive`
  and `scl.drive`. The roles of the other transport are ignored. A UART
  transport adds `tx.drive`.

| Type | Settings | Phase |
|---|---|---|
| `bus.spi` | sclk, mosi, cs0 to cs3, boot0 | P2 |
| `bus.i2c` | sda, scl, boot0 | P2 |
| `actuator.pwm_dir` | pwm_pin, dir_pin | P2 |
| `actuator.servo_pwm` | pwm_pin | P2 |
| `link.aux` | nrst (a pin of the main) | P2 |
| `link.aux` | miso, sda, scl (roles on the aux) | P3 |
| `actuator.aux_pwm_dir`, `controller.aux_cascade_pid` | pwm_pin, dir_pin | P3 |
| `actuator.aux_servo_pwm` | pwm_pin | P3 |

- **Saved layouts** without these params load them as `auto`
  ([core.md](../../docs/protocol/core.md)).
- The settings, the signal of §4, the refusal Detail and the new warning code
  bump no version: the descriptor hash changes, and no release has shipped
  core v15 or link v4.

## 4. `auto` (D-9)

One pure function, shared by the firmware and the host, turns a setting into
a fixed level from the MCU table, the pin, its function and, for SPI, the
real clock:

1. Start at today's level: on STM32 `medium`, or `low` for an open-drain
   reset line; on the ESP32-S3 the pin's own reset default (`medium` on
   GPIO17 and GPIO18, `very_high` on GPIO19 and GPIO20, `high` on the others).
   A pin with a lower limit (§2) starts, and stays, at most at that limit.
2. For an SPI pin on a chip with ratings, take the lowest level at or above
   that whose rating is at least twice the clock. Past the last one,
   `very_high`.

| Real SPI clock | H723 pins | F411 MISO |
|---|---|---|
| up to 12.5 MHz | medium | medium |
| up to 25 MHz | medium | high |
| up to 30 MHz | medium | very_high |
| up to 42.5 MHz | high | very_high |
| above | very_high | very_high |

**The real clock** (D-21) is the one the SPI driver reports after it opens
(`SpiMaster::actualHz()`), not `clock_hz`. The H723 only halves its 80 MHz, so
15 MHz asked runs at 10 MHz. `bus.spi` gets a read-only signal with it, which the
host uses for the same choice and for the warning of D-17. Before the bus
runs, the host has no value and says so. The driver may not know the clock
yet: an ESP32-S3 bus learns it from its first chip select. The signal is then
0, and `auto` gives the default level. The clock is fixed from start on, since
`clock_hz` needs a restart and nothing reopens the SPI unit. On `bus.sim` it is
a constant.

`auto` on the ESP32-S3 writes the pin's default rather than skipping the
write, since an earlier setting survives a pin reset (§1).

## 5. Applying a level

- **One call per platform** (D-27): `pin_drive::set(pin, level)` writes the level of
  an open pin and nothing else about it. It is `OSPEEDR` on the STM32s and
  `gpio_set_drive_capability()` on the ESP32-S3, both short register writes
  without a wait. The drive belongs to the pin, so the hardware drivers and
  interfaces don't know the settings.
- **At open**, a driver sets up its pins with a constant of its own, as before.
  The module then resolves its settings and calls `set()` on each pin: a bus
  before its first transfer, an actuator while its output is still forced off.
- **Live, while disarmed** (D-8). The module's change hook does the same, in the
  loop that also runs its transfers.
- **A reopen keeps it.** An I2C recovery reopens the bus, which writes the
  driver's constant again on the STM32. The module applies its levels
  afterwards. The recovery itself stays at `low` on STM32.
- **Compensation cell** (D-10). The first level that needs it enables it, on the
  H7 and the F4; it then stays on until reset. `set()` never waits for its
  ready flag. It may also change the H723's flash pins, which already run at
  `high` without it (`octospi/src/indirect.cpp`); P5 checks the flash with it on.
- **Shared code.** Modules use `core::PinDrives`, which binds the settings of a
  type's pins, resolves them and applies them. They never name a register.

## 6. The aux (D-6, D-7, D-11, D-12)

A new request, **PIN_DRIVE** (`0x0D`, response `0x8D`), sets the levels. The
aux stores nothing across sessions.

1. **New session.** The aux puts its link pins at the default level and
   forgets channel levels, on the same flag that resets its mailbox. HELLO
   therefore always runs at a known level. The levels survive a further
   CONFIGURE and START in the same session (a timeout change).
2. **After HELLO, before CONFIGURE,** DriveLink resolves every level with
   the aux's board table and the bus's real clock, and sends the list. It does
   so also when there are no channels to configure. A node without channels
   then counts as cyclic only after a good reply that followed the change;
   today it does so at once, so a bad level would make `LinkDown` flap.
3. **The aux checks the whole list** before it changes anything. It answers
   at the old level and changes the link pins once DriveLink has
   acknowledged the answer. Channel levels take effect when START opens the
   pins. `LinkSlave` learns of the acknowledgement today only for its program
   handler, which the S3 app lacks, so P3 generalises that.
4. **A live change** while disarmed restarts the session (D-22), as a changed
   closed-loop rate does today. `LinkDown` blocks ARM until the link is back,
   and the new list goes out by steps 1 to 3. An ARM that races the change
   finds the link down instead of a refused request in a running session.

- **An entry** names a link role or a channel pin, and a fixed level, never
  `auto`. The bytes are in [phase-p3.md](phase-p3.md#pin_drive).
- **UNSUPPORTED is tolerated for this request only**, in the normal session and
  in an update. The link goes on at the default levels, and a new latched
  `link.aux` warning that doesn't block ARM says so (D-23).
- **The bootloader** accepts link roles and refuses channel pins. P3
  leaves about 1.0 KB of its 32 KB free (1,076 bytes in `boot_i2c`). The order is HELLO, PIN_DRIVE,
  UPDATE_STATUS, with PIN_DRIVE once per session, not on each repeated HELLO.
- **PIN_DRIVE never ends the bootloader's reset window.** `LinkSlave` handles it
  itself, not the program handler, where any request but UPDATE_STATUS keeps
  the aux in its bootloader.
- **Updates.** `UpdateDriver` has its own steps and starts from a new session, so
  it sends the link roles itself, with the board table of the update's target,
  once the bootloader answers and before UPDATE_BEGIN. ENTER_BOOTLOADER still
  goes first after an NRST pulse. After BOOT_APP the normal session follows.
- **ROM recovery** talks to ST's ROM, so the aux's roles don't apply. The main's
  own pins keep their settings.
- **Version.** The link stays v4, which no release has shipped (D-11).
- **CONFIGURE doesn't change.**

## 7. Failures

| Case | Result |
|---|---|
| A level a main's chip or pin lacks | Refused with its own Detail when set, and by the layout validation (D-16) |
| A level an aux channel pin lacks | DriveLink knows the board only from HELLO, so the channel is refused then, as for any setting its pin can't serve: `ConfigRejected`, which blocks ARM |
| A level an aux link pin lacks | The role stays at the default, with the warning of D-23 |
| A level rated below the real SPI clock | Allowed; the host warns (D-17) |
| A level changed while armed | Refused, `LockedWhileArmed`, as today |
| A level that breaks the aux link | `LinkDown`, which blocks ARM, until the setting changes. No automatic fallback (D-18) |
| An aux app or bootloader without PIN_DRIVE, or one that refuses the list | Default levels and the warning of D-23 (D-29). An app from before P3 has another board table hash and stops at `BoardMismatch` first, so this is mostly an older bootloader |

With `LinkDown` the main still answers the host, so the setting can always be
changed back. No safety rule changes.

## 8. Host (D-15)

- The CLI and generic screens show the settings from their descriptors with
  no new code.
- The library exposes, for a pin, the levels its chip supports, their
  ratings or currents and what `auto` picks, from the shared tables and the
  real-clock signal of §4.
- The GUI shows a pin's drive beside the pin instead of as a separate row,
  with that information and the warning of D-17.
- vdev and `bus.sim` accept the settings and the message, and tests can read
  the level applied.

## 9. Facts and evidence

| Fact | Source |
|---|---|
| H723 output timing per level, "compensation system enabled" for 10 and 11 | DS13313 Rev 5, table 54 (HSLV off, VDD at least 2.7 V, 50 pF) |
| F411 output timing per level; compensation cell above 50 MHz, noted on 10 and 11 | DS10314 Rev 8, table 55 (VDD at least 2.7 V) |
| F411 PC13 to PC15: at most 2 MHz at 30 pF | DS10314 Rev 8, pin notes |
| H723 PC13 to PC15: at most 2 MHz at 30 pF, one output at a time (its text names PC13 and PC15) | RM0468 Rev 3, backup domain, page 246; the datasheet gives only their 3 mA |
| ESP32-S3 drive values 0 to 3: about 5, 10, 20 and 40 mA | ESP32-S3 TRM v1.8, IO MUX drive strength |
| ESP32-S3 default drive: GPIO17 and 18 10 mA, GPIO19 and 20 40 mA, others 20 mA | ESP32-S3 datasheet v2.2, pin overview, note 5 |
| ESP32-S3 at the top level: 40 mA source, 28 mA sink | ESP32-S3 datasheet v2.2, DC characteristics |
| H723 compensation cell: EN, CS, READY and HSLV in `SYSCFG_CCCSR`. The manual doesn't name the clock it needs | RM0468 Rev 3, pages 515, 536 and 537 |
| The cell runs on the CSI clock, enabled before EN; no wait is asked for | RM0455, section 11.3.11, for the same cell in the STM32H7A3 (read in an unofficial copy). Assumed for the H723 until P5 reads READY |
| F411 compensation cell: `CMP_PD`, bit 0 of `SYSCFG_CMPCR` | RM0383, pages 175 and 179 |
| GPIO17 and 18 have two register values swapped; the IDF call handles it | IDF 5.5.2, `hal/esp32s3/include/hal/gpio_ll.h` |

**The lost cycles in #333.** In the 9c bench evidence, two runs with both
ends at `high` lost about 13% and 1% of the cycles, and the run after both ends
were changed to `medium` lost none. Both ends changed together, so which one
mattered is unknown. A later closed-loop run at `medium` still lost 24 of
12800. `medium` is better on that harness, not proven clean.

**Not checked yet** (see [workflow.md](workflow.md#facts-to-check)): the RP2350's
exact values.
