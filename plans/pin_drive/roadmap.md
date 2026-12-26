# Pin drive — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. When a
phase starts, its detailed plan is made with the user and recorded once in
`phase-<id>.md`, linked from its section here.

Sizes are changed lines of code, tests and docs, without generated outputs.

---

## P0 — Plan

**Scope:** this folder and the root `CLAUDE.md` row.

**Depends on:** none.

**Gate:** `python tools/validate.py --only gen`.

---

## P1 — Levels, `auto` and the generator

**Plan:** [phase-p1.md](phase-p1.md).

**Scope:**
- The level tables for the three MCUs in `hwcaps/defs/` and its generator:
  register values, ratings, pin defaults, pin limits and the compensation
  flag (design §2).
- The pure function that resolves a setting to a level (design §4), with
  tests for every clock boundary and each MCU's defaults.
- The `drive` key in `tools/gen`: the expansion, its checks and generator
  tests (design §3). No type uses it yet, so no descriptor changes; the rule
  that an output pin must have the key starts with P3, when all types do.
- The tables change every board's hwcaps hash, so a main and an aux from
  different sides of P1 stop at `BoardMismatch` until both are flashed. The
  F411 bootloader links these tables, so the PR records its images' sizes.
- The facts of [workflow.md](workflow.md#facts-to-check) marked P1.

**Size:** about 1000 to 1400 lines.

**Depends on:** P0.

**Gate:** the affected checks.

---

## P2 — Main controllers

**Plan:** [phase-p2.md](phase-p2.md).

**Scope:**
- The `drive` settings of `bus.spi`, `bus.i2c`, `actuator.pwm_dir`,
  `actuator.servo_pwm` and `link.aux` `nrst`.
- The H723 and ESP32-S3 modules set a level after they open their hardware and
  change it live (D-27); the I2C reopen keeps it; the compensation cell (design §5).
- The real-clock signal of `bus.spi` (D-21).
- The refusal Detail (D-16), and vdev and the native backends recording the
  level applied.
- Native tests: `auto` gives today's level for every pin at the default
  clock, `auto` from the real clock where it differs from `clock_hz`, live
  change, refusal while armed, a saved layout without the settings.
- `docs/protocol/`, the affected READMEs (the STM32 GPIO one says its calls
  are for setup only, which `setSpeed()` changes) and
  [adding-a-module.md](../../docs/adding-a-module.md) and
  [adding-a-target.md](../../docs/adding-a-target.md).

**Size:** about 1800 to 2400 lines.

**Depends on:** P1.

**Notes from P1:**
- Use `hwcaps::resolveDrive()` (`drivelink/hwcaps/drive.hpp`) with
  `SpiMaster::actualHz()`, and 0 until the bus is open. It returns the entry to
  write, or nullptr for a level the chip or pin lacks (the refusal of D-16).
  `PinNeed::drive_param_id` names a pin's setting.
- An `Mcu` built by hand has no drive table, so everything resolves to
  nullptr there: `kSimMcu` in `mod_bus/src/sim/bus_sim.cpp` and the test
  boards. Give one a table where its level matters.
- `register_value` on the ESP32-S3 is the `gpio_drive_cap_t`. The IDF call
  swaps values 1 and 2 on GPIO17 and GPIO18 itself.
- The H723 compensation cell is `SYSCFG_CCCSR` (offset 0x20): EN is bit 0, CS
  bit 1 (0: the cell's own code), READY bit 8. HSLV, bit 16, must stay 0: above
  2.5 V the manual calls it possibly destructive (RM0468 Rev 3, pages 515 and 536). Those pages
  don't say which clock the cell needs: check that (CSI) before writing it.

**Gate:** `ci:full` (every image's descriptors change). No bench runs
(D-19); the PR names the bare-board checks left to P5.

---

## P3 — Aux link and aux controllers

**Plan:** [phase-p3.md](phase-p3.md).

**Scope:**
- PIN_DRIVE in `protocol/`, `mod_aux_link` and `aux_controller/common/`, with
  the session rules of design §6, including `UpdateDriver`'s steps and the
  acknowledged-answer hook in `LinkSlave`.
- The warning of D-23.
- The role settings on `link.aux` and the `drive` settings of the aux
  actuators and `controller.aux_cascade_pid`. The generator now requires the
  key on every output pin.
- The S3 and F411 auxes: link and channel pins, and the F411 bootloader's
  link roles.
- `bus.sim` and vdev, [aux-link.md](../../docs/protocol/aux-link.md) and the
  READMEs.
- Native tests: codec round trip and malformed lists, order against HELLO
  and CONFIGURE, a new session returning to the default, the change after the
  acknowledged answer, UNSUPPORTED tolerated in a session and in an update, a
  live change followed at once by ARM, a node without channels whose link
  breaks at the new level, a level the aux's pin lacks, the bootloader's
  refusals, and PIN_DRIVE inside the reset window leaving the app to start.

**Size:** about 2000 to 2800 lines. Its plan splits it if it finds more.

**Depends on:** P2.

**Notes from P1:**
- The generator accepts a missing `drive` key today. Refuse it in
  `load_item()` for `OUTPUT_FUNCTIONS` (`tools/gen/model.py`), and give the
  fixtures' output pins the key; `led` in `fixture.drive.yaml` lacks it on
  purpose.
- The F411's MISO is an output there: `resolveDrive()` treats `SpiMiso` as an
  SPI pin, so pass it the link's clock.
- Bootloader images before this initiative: `boot_spi` 30,056 bytes and
  `boot_i2c` 30,300 of 32,768.

**Notes from P2:**
- The native test "the H723 bus layout fits the heap" has 472 B left, and each setting
  of a `link.aux` costs about 56 B a node: three more on its two nodes leave about 136 B.
- `pin_drive::set(pin, level)` (`firmware/components/pin_drive/`) writes a level on both
  auxes too. The backends are in `module_adapters` and `module_adapters_idf`,
  which the aux apps link already. Neither needs DriveLink's core.
- On the F411 it enables the compensation cell for `high` and `very_high`. The
  bootloaders don't link `module_adapters`; if they need levels, `stm32_gpio`'s
  `setSpeed()` and `enableCompensation()` are what to call.
- `core::PinDrives` binds a type's local pins to the main's MCU. The aux types
  can't use it: resolve their settings with the aux board's MCU, and check them
  in `layout_validation.cpp` and `ParamService::driveAccepted()`, which both skip
  types with `remote_pin_needs`.
- `Bus::actualClockHz()` is the clock for `resolveDrive()` on the aux link's pins. It
  is 0 when not known, which gives the default level.

**Gate:** `ci:full`. The PR records both F411 bootloader images' sizes
against 32 KB. No bench runs (D-19). It merges before the next release (D-11).

---

## P4 — Host library and GUI

**Plan:** [phase-p4.md](phase-p4.md).

**Scope:** design §8: the library's levels and `auto`'s choice for a pin, the
GUI's drive beside its pin on the settings and Aux pages, the rating warning,
and their tests.

**Size:** about 1100 to 1500 lines.

**Depends on:** P3.

**Notes from P3:**
- `hwcaps::linkPin(board, function)` gives an aux board's link pin (`Board::link_pins`,
  in the shared library), for `resolveDrive()` with the role's function. The roles:
  `miso.drive` is `SpiMiso`, `sda.drive` `I2cSda`, `scl.drive` `I2cScl`.
- `host/data/planning.json` carries the `drive` ids of the aux types' pins. The link
  roles have no pin param, so it doesn't name them: P4 adds what the GUI needs of the
  roles and the link's clock.
- `link_aux` code 19, `DriveNotApplied`, is a latched warning: show it beside the link's
  settings.
- A change while disarmed drops the link for a moment (a new session). A device set
  while armed answers `LockedWhileArmed`, as for every drive setting.

**Gate:** the affected checks.

---

## P5 — Bench

**Plan:** [phase-p5.md](phase-p5.md).

**Scope:** every hardware check of this initiative, run with `/bench-run`,
and the fixes it needs. Its plan settles the pins and asks for the approvals
that [bench.md](../../docs/bench.md) requires.
- The bare-board checks P2 and P3 left out, on the S3 and the H723.
- Per board (S3 main, H723, S3 aux, F411): the default and one override on each
  link and output pin, over SPI and I2C, each confirmed by a register read and a
  working link or output (D-13).
- A live change of the link pins on SPI and I2C, on the main and on the aux; an
  I2C bus reopened on the main keeps its levels; a restart of the aux
  returning to the default and then to the setting; and SAVE with a reboot.
- The clock of a real SPI bus reaches the GUI: the `bus.spi` rows on Layout and the
  aux's `miso.drive` row on the Aux page name it, and a level rated below it warns.
  vdev has no `bus.spi`, so P4 tested this on made-up snapshots only.
- The F411 bootloader: an update with a changed link level, and an update of an aux
  whose bootloader predates PIN_DRIVE (it runs at the defaults with `DriveNotApplied`).
- `high` on the H723 and the F411: the compensation cell reports ready, and the
  H723's flash still reads and writes with it on. On the H723 read READY
  (`SYSCFG_CCCSR` bit 8): its CSI clock comes from another part's manual (design
  §9). If READY never sets with CSI on, try with HSI also on. If that sets it,
  fix `enableCompensation()`; if not, record that the two upper levels run
  without compensation there, and take the choice between keeping and refusing
  them to the user.
- A level that breaks the link, if one is found: `LinkDown` stays until the setting
  changes, and the host recovers it.

**Size:** about 200 to 400 lines, plus fixes.

**Depends on:** P1, P2, P3, P4.

**Gate:** its bench steps pass, or are deferred to the
[open hardware checks](../hardware-checks/README.md) with pass criteria. The F411
was not connected on 2026-12-23.
