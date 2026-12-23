# P3 — Aux link and aux controllers

The plan for phase P3 of [Pin drive](roadmap.md#p3--aux-link-and-aux-controllers), agreed on
2026-12-23 with the orchestrating session (D-25). Progress, results and the
handoff are in the PR description. It implements design §6 and §7.

**Goal:** every output pin of an aux, its link pins included, has its `drive` setting,
sent by the new PIN_DRIVE request, on the F411 and the ESP32-S3.

**Not in scope:** the host library and GUI (P4) and all hardware checks (P5).

## PIN_DRIVE

Request `0x0D`: `count u8` (1 to 34), then `count` entries of 3 bytes. Response `0x8D`:
`result u8, index u8`. The link stays v4 (D-11).

| Entry field | Values |
|---|---|
| `target u8` | 1 link role, 2 channel pin |
| `id u8` | role: 1 MISO, 2 SDA, 3 SCL; or the aux's pin code |
| `level u8` | 1 low, 2 medium, 3 high, 4 very_high |

| Result | Meaning |
|---|---|
| 0 Ok | The whole list is accepted; `index` is 0 |
| 1 UnknownTarget | A role this link lacks, a pin no module may use, or a channel pin sent to a bootloader |
| 2 LevelMissing | The chip or the pin lacks the level |

A wrong length, a count outside 1 to 34, an unknown target kind, a level outside 1 to 4 or
a repeated target is REJECTED (malformed); a released motor is REJECTED (wrong state).
Nothing changes unless the whole list is accepted. An accepted list replaces the last one.

DriveLink lists every link role of the transport, and each channel output pin once if
it is a usable output of the aux's board and has the level. A channel it refuses is left
out, and CONFIGURE's rules report the reason.

| Answer | DriveLink does |
|---|---|
| UNSUPPORTED, result 1 or 2, REJECTED (malformed) | Goes on at the default levels with `DriveNotApplied` |
| REJECTED (wrong state) | In a session: holds, then starts a new one. In an update: asks again, with a bound, as for ENTER_BOOTLOADER |

## New ids

| Type | Items |
|---|---|
| `link.aux` | `miso.drive` 6, `sda.drive` 7, `scl.drive` 8 |
| `actuator.aux_pwm_dir` | `pwm_pin.drive` 8, `dir_pin.drive` 9 |
| `actuator.aux_servo_pwm` | `pwm_pin.drive` 17 |
| `controller.aux_cascade_pid` | `pwm_pin.drive` 13, `dir_pin.drive` 14 |
| `link_aux` diagnostics | `DriveNotApplied` 19, a latched warning |

## Order

| Path | Order |
|---|---|
| Session with channels | new-session flag (link pins to default, list forgotten), HELLO, PIN_DRIVE, CONFIGURE, START |
| Session without channels | the same up to PIN_DRIVE; cyclic after a good reply to a command that carried the acknowledgement |
| HELLO answered while armed | PIN_DRIVE, then the wait for the disarm |
| New timeout | CONFIGURE and START; the levels stay |
| Live change, disarmed | a new session |
| Change that reaches the loop while armed | stored; a new session after the disarm (D-30) |
| Bootloader | HELLO, PIN_DRIVE once per session with the link roles, UPDATE_STATUS |
| Update | HELLO, ENTER_BOOTLOADER, new session, HELLO, PIN_DRIVE, UPDATE_STATUS, UPDATE_BEGIN |
| After an NRST pulse | ENTER_BOOTLOADER first, then as above |
| BOOT_APP, ROM recovery, held in reset | no PIN_DRIVE |

## Facts checked

| Fact | Source |
|---|---|
| The aux drivers set their link pins only when they open; a recovery leaves the level alone | the F411 and S3 slave drivers |
| `auto` on SDA and SCL is `medium`, the level the F411's driver opens them at: the table's open-drain default is only for `GpioOpenDrain` | `defaultLevel()` in `hwcaps/src/drive.cpp` |
| On the S3 a pin keeps its drive after its release | `pin_drive_idf.cpp`, checked by P2 in IDF 5.5.2 |
| F411 compensation cell: `SYSCFG_CMPCR` (0x20), enable bit 0, READY bit 8 | RM0383, §7.1 and §7.2.7, checked by P2 |
| Staged settings are stored after the arm transition and before the instances tick | `core/src/loop.cpp` |

## Steps

1. **Codec and board data.** PIN_DRIVE in `protocol/`; `link_pins` (function and pin) in
   the hwcaps aux boards, in the board hash (D-28).
   *Tests:* round trip, every malformed case, the link pins against the `link_only`
   pins and the aux targets' own pins, and `medium` for the F411's SDA, SCL and MISO
   at `auto`.
2. **Aux side.** `LinkSlave`, the HAL, the channel opens and the F411 bootloader.
   *Tests:* the change only after the acknowledgement; the default on a new session; levels
   kept over CONFIGURE and START; a list refused as a whole; wrong state; the
   bootloader's refusals; PIN_DRIVE inside the reset window; a channel's level set before
   its force is released.
3. **Definitions and generator.** The settings, the diagnostic, and the `drive` key
   required on every output pin.
   *Tests:* a missing key refused for `gpio` and `aux_pin` pins.
4. **DriveLink's engine and `UpdateDriver`.**
   *Tests:* the order; UNSUPPORTED, a refused list and both REJECTED reasons in a session
   and in an update; two channels on one pin; a node without channels whose link breaks;
   a live change followed by ARM; a change that arrives while armed; once per session in
   the bootloader; after an NRST pulse; nothing sent to a held aux or ST's ROM.
5. **Modules, `bus.sim` and vdev.**
   *Tests:* `ConfigRejected` for a missing level, the warning raised and cleared, a saved
   layout without the settings.
6. **Docs:** aux-link.md, aux-update.md, the affected READMEs, design §6 and §7, notes
   for P4 and P5.

## Gate

The affected checks once before the review, and `ci:full`. No bench run (D-19): the PR
names the bare-board checks left to P5. The PR records both F411 bootloader images'
sizes, each at least 1,000 bytes below its 32,768. The H723 heap test keeps its limit and
its way of counting.

## Exit criteria

- With every setting at `auto`, each aux pin runs at the level it has today, for a real SPI
  clock up to half that level's rating.
- A level that breaks the link keeps `LinkDown` raised, without a flap, until it is changed.
- An aux without PIN_DRIVE runs and updates at the default levels, with the warning.
