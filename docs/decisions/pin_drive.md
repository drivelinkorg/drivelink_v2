> **Frozen record.** Moved unchanged from
> `6625d032:plans/pin_drive/decisions.md` when the initiative finished and never
> edited; its links are not checked (handbook/D-23). Outside `plans/`, cite a
> row as `pin_drive/D-<n>`. The index of every decision log is
> [README.md](README.md).

# Pin drive — Decisions

Every decision taken with the user, in order. A change adds a row and marks
the old one "superseded by D-n". D-1 to D-15 were taken in the planning
interview on 2026-12-23; D-16 to D-20 were proposed in the plan the user
approved the same day; D-21 to D-23 in the review of the plans PR
([#362](https://github.com/drivelinkorg/drivelink_v2/pull/362)) the same day; D-24 and
D-25 when the user started P1 to P4. The evidence is in [design.md](design.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-23 | Levels | Named levels `auto`, `low`, `medium`, `high`, `very_high`. A table per MCU in `hwcaps` maps them to registers and rated MHz, so a new controller only adds a table. |
| D-2 | 2026-12-23 | Scope | All configurable output pins now: SPI, I2C, motor, servo, BOOT0 and reset pins of the mains, and the aux's link and channel outputs. Wider than #333, which asked for SPI only. |
| D-3 | 2026-12-23 | Granularity | Every pin has its own setting. |
| D-4 | 2026-12-23 | Definitions | The setting is generated beside its pin (`sclk.drive`) from one YAML key on the pin item, as `source` items expand. |
| D-5 | 2026-12-23 | Exclusions | Host UART TX, USB, flash, LEDs and the aux driver-enable pin keep fixed levels. Open-drain I2C and reset lines are included. |
| D-6 | 2026-12-23 | Aux delivery | A separate aux link message after HELLO and before CONFIGURE carries the levels of the link pins and of all aux channel pins. Each session starts at a safe default level and the aux stores nothing. CONFIGURE doesn't change. A wire change, approved by the user. |
| D-7 | 2026-12-23 | Link pins | The aux's link pins are named by role, so the message serves SPI, I2C and a later UART link. `link.aux` has one setting per role: MISO, SDA and SCL now, TX later. |
| D-8 | 2026-12-23 | Timing | A level changes live while disarmed (`locked_while_armed`) and persists with SAVE. #333 proposed `reboot_required`. |
| D-9 | 2026-12-23 | Auto | `auto` is the default and keeps today's level. It rises only on SPI pins, when the clock exceeds half the level's rated MHz at 50 pF. The ESP32-S3 has no ratings and stays at its default. |
| D-10 | 2026-12-23 | Compensation | The STM32 I/O compensation cell is enabled only when a pin first uses `high` or `very_high`. |
| D-11 | 2026-12-23 | Link version | The message extends aux link v4 without a bump, since no release has shipped v4. An UNSUPPORTED answer to it leaves the aux at its default level with a warning. It must land before the next release. |
| D-12 | 2026-12-23 | Bootloader | The aux bootloader accepts the levels of its link pins only. |
| D-13 | 2026-12-23 | Bench | A smoke check only: the default and one override per board. It shows that the settings work, not that they reduce errors or which end of a link matters. |
| D-14 | 2026-12-23 | Base | The work starts from `aux_controller-phase-11` (#355, still open), an exception to "Never stack on an open branch", as aux_controller/D-44 was. The PRs move to `main` once #355 merges. Superseded by D-24. |
| D-15 | 2026-12-23 | Host | The host works out the supported levels and `auto`'s choice from the shared tables, and a small GUI phase shows the drive beside its pin. |
| D-16 | 2026-12-23 | Validation | A level the chip or pin lacks is refused with its own wire Detail, never rounded to another level. |
| D-17 | 2026-12-23 | Validation | A level rated below the SPI clock is allowed, with a warning on the host: a rating assumes a load the firmware can't know. |
| D-18 | 2026-12-23 | Failure | A level that breaks the aux link shows as `LinkDown`, which blocks ARM, until the setting changes. There is no automatic fallback. |
| D-19 | 2026-12-23 | Phases | An initiative with all bench and HIL work in the last phase (the user's constraint). P2 and P3 merge without the bare-board checks that `CLAUDE.md` asks for when device firmware changes; native tests check that `auto` keeps today's levels. |
| D-20 | 2026-12-23 | Initiative | Folder `plans/pin_drive/`, phase prefix `P`, branches `pin_drive-phase-<id>`. |
| D-21 | 2026-12-23 | Auto | `auto` and the rating warning use the real SPI clock that the driver reports, not `clock_hz`, which the H723 rounds down (15 MHz asked runs at 10 MHz). `bus.spi` gets a read-only signal with it so the host makes the same choice. A wire addition, approved by the user. Chosen over a host copy of each chip's divider rule and over the requested clock. |
| D-22 | 2026-12-23 | Live change | A changed aux level restarts the aux session, as a changed closed-loop rate does, and goes out by the normal startup path. Chosen over sending it in the running session, where an ARM right after the change could end in a refusal, a lost link and a latched Fault. |
| D-23 | 2026-12-23 | Diagnostics | A new latched `link.aux` warning that doesn't block ARM says the drive settings aren't applied, for D-11. A wire addition, approved by the user. Chosen over showing it only in `last_refusal`. |
| D-24 | 2026-12-23 | Base | The phases merge into an integration branch `pin_drive`, cut from `aux_controller-phase-11` after a sync with `main`. The user merges it into `aux_controller-phase-11` after P4. Supersedes D-14. Its target after P4 is superseded by D-35. |
| D-25 | 2026-12-23 | Process | One session orchestrates P1 to P4: it takes the phases' decisions inside this design, the PIN_DRIVE bytes included, and merges their PRs into `pin_drive`. A wire change the plan doesn't list and any safety-rule change still go to the user. |
| D-26 | 2026-12-23 | Process | A phase runs one full `validate.py affected` before its PR is first pushed for review. After the review's fixes it runs only the checks closest to them, and CI covers the rest before the merge. The user's decision, to save time. |
| D-27 | 2026-12-23 | Applying | One call per platform, `pin_drive::set(pin, level)`, writes a level at open, on a live change and after an I2C reopen. The drive belongs to the pin, whatever peripheral uses it. Chosen over an argument to each driver's open plus a live call on each hardware interface, as design §5 first had it. |
| D-28 | 2026-12-23 | Aux link | An aux board's table names its link pins by function (`link_pins`), and they are part of its hash, as all board data is. Chosen over keeping them out of the hash, which would only help an unreleased build. Decided under D-25. |
| D-29 | 2026-12-23 | Failure | An aux that answers PIN_DRIVE with UNSUPPORTED, a refused entry or REJECTED (malformed) runs at the default levels, with the warning of D-23. REJECTED (wrong state) can be transient: a session holds and starts again, as for any refused request, and an update asks again with a bound. Decided under D-25. |
| D-30 | 2026-12-23 | Live change | A drive setting that reaches the loop just after an ARM is stored and takes effect with a new session after the disarm, so an armed link is never disturbed. Decided under D-25. |
| D-31 | 2026-12-23 | Host | The host describes a pin's drive for the pin its row shows, staged or running, and at the running clock, and offers only levels that both pins have, as the firmware accepts them. Decided under D-25. |
| D-32 | 2026-12-23 | Host | On a bus that takes either transport (`bus.sim`), the GUI shows the link roles of the chosen aux board's transport, or every role without a board. Decided under D-25. |
| D-33 | 2026-12-23 | Host | The GUI keeps the last real clock of a bus until the next boot, a disconnect, or the bus leaving the layout, since the clock is fixed once the bus runs. A clock of 0, or none yet, gives no rating warning. Decided under D-25. |
| D-34 | 2026-12-23 | Host | When the device doesn't match the planning catalogue, the drive settings stay plain rows of their own, because the catalogue's ids can't be trusted then. Decided under D-25. |
| D-35 | 2026-12-24 | Base | #355 merged into `main` before `pin_drive` was ready, so `pin_drive` goes into `main` (#385, merged by the user), after a merge of `main` into it. P5 then works from `main`. Supersedes the target in D-24. |
