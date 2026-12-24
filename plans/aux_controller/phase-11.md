# Phase 11 — ROM recovery

The host recovers an F411 aux whose own bootloader no longer answers: the
main starts the STM32 ROM bootloader through BOOT0 and NRST and writes the
aux bootloader back over the link's own bus, SPI or I2C. The app then goes in
with 10b1's normal update. Design: [design.md](design.md) §8. Decisions: D-44
to D-50 in [decisions.md](decisions.md). Agreed with the user on 2026-12-22.

## Starting

- The branch is `aux_controller-phase-11`, based on
  `aux_controller-phase-10b1`
  ([#353](https://github.com/drivelinkorg/drivelink_v2/pull/353), open: only
  its bench runs remain). The PR targets that branch and moves to `main` once
  #353 merges (D-44). When 10b1's bench changes something, the user says so
  and it is merged in here.
- Read: [workflow.md](workflow.md), the Phase 11 section of
  [implementation.md](implementation.md), design §6.2 and §8,
  [aux-update.md](../../docs/protocol/aux-update.md), the
  [mod_aux_link](../../firmware/components/mod_aux_link/README.md) and
  [mod_bus](../../firmware/components/mod_bus/README.md) READMEs, and the
  `CLAUDE.md` files on the path of every file you edit.
- The safety rules and aux link v4 don't change; ask before changing one.
- The bootloader images have about 2.4 KB left: add only the descriptor.

## Facts checked (2026-12-22)

From ST's AN2606 Rev 71, AN4286 Rev 17 (SPI) and AN4221 Rev 16 (I2C):

- **Entry:** BOOT0 high and BOOT1/PB2 low at reset. The ROM needs at least
  74.5 ms before it listens. It uses the first 12 KB of SRAM.
- **Interface choice:** USART, then USB, then I2C and SPI. No USB host may be
  connected until the ROM has picked the interface, so the F411's USB cable
  stays unplugged for a recovery.
- **SPI:** SPI2 slave on PB12–PB15, mode 0, at most 8 MHz, and at least 15 µs
  between bytes, so a continuous burst needs 500 kHz or less. Protocol V1.1.
- **I2C:** I2C2 on PB10/PB3 at 0x39, up to 400 kHz. Protocol V1.1, which has
  the no-stretch write (0x32) and erase (0x45): the ROM answers BUSY (0x76)
  and never holds the clock. A gap over 1 s inside a command resets the ROM.
- **Flash:** the ROM assumes a 1.62–2.1 V supply, so it programs by byte.
- **Protection:** readout protection level 2 disables the ROM. With level 1
  it refuses all but the identification commands. Recovery never sends a
  protection or option-byte command.

## The wire (core v15, family 10, no version bump)

| Op | Request body | Reply body |
|---|---|---|
| RECOVER 6 | BEGIN's 57 bytes | empty |
| STATUS 5 | empty | 60 bytes: 10b1's 59, then kind u8 (0 update, 1 recovery) |

- WRITE, FINISH, ABORT and STATUS serve a recovery as they serve an update.
  BEGIN doesn't change. A BEGIN while a recovery is active, or the reverse,
  is Busy/AuxUpdateActive.
- **States:** Entering (others held, ROM entered, chip checked), Erasing,
  Receiving, Verifying, Starting (BOOT0 low, NRST pulse), Done (the aux
  bootloader or its app answered HELLO).
- **New detail:** AuxRecoveryWiring 80: `boot0` or the target's `nrst` isn't
  set, or another aux on the bus has no `nrst`.
- **New errors:** Rom 11 (the ROM didn't answer or refused; `error_detail`
  is the step) and Chip 12 (`error_detail` is the product ID it reported).
- **After an interrupted recovery** a new one starts over; it doesn't resume.

## Steps

Commit at the end of each step (`aux_controller 11: <what>`).

1. **Protocol.** `registry.yaml` (op, kind, detail, errors), codecs, the
   bootloader image names, the Python reference, `docs/protocol/`. Tests:
   round trips, exact lengths, malformed bodies.
2. **Bus.** `bus.spi` and `bus.i2c` can raise BOOT0 and run ROM transfers for
   one node that has claimed the bus: a slow SPI clock for those transfers,
   write-only and read-only I2C at 0x39. Both platforms. Tests: claim and
   release, BOOT0 low on every release and stop, refusals while claimed,
   cyclic traffic back at its own clock.
3. **ROM driver.** A pure `RomDriver` in `mod_aux_link`, one bus transfer per
   tick: enter, synchronize, check the chip (0x431), erase sectors 0–1, write
   and read back each block, check the SHA-256, restart. The first block,
   which holds the reset vectors, is written last, after the SHA-256 matches,
   so an interrupted recovery leaves nothing that starts. A simulated F411
   ROM for both buses. Tests: a full recovery, lost and corrupted bytes,
   NACK, BUSY, a silent ROM, a wrong chip, readout protection, a flash
   fault, a power cut and an abort at every step.
4. **Node and core.** RECOVER with its refusals (armed, wiring, image, OTA or
   update active); every other aux on the bus held in reset and silent, and
   released on every exit; ARM blocked. `bus.sim` gets the ROM and a
   bootloader sector. Tests: each refusal, a second aux held and released,
   a recovery followed by an update through the core.
5. **Bootloader images.** An app descriptor in `boot_spi` and `boot_i2c`
   (`f411_boot_spi`, `f411_boot_i2c`), stamped by the build. A normal update
   refuses them and a recovery refuses everything else. Tests: image and
   tool tests; the images still fit their 32 KB.
6. **Host.** Library, CLI `aux-recover NODE BOOT_IMAGE [APP_IMAGE]` (with the
   app image it goes on to the normal update), agent routing, ROS names, an
   end-to-end vdev test.
7. **Bench tools and docs.** `bench_fw.py f411` erases the aux bootloader on
   request; the case `recover` in `aux_hil_bench.py`, which prompts for the
   BOOT0 button; the S3 aux's reset line in the harness roles;
   `docs/bench.md`, READMEs, design §8, the hardware checklist, and the note
   for the GUI phases.

## Gate

The affected set with `ci:full`; `aux-f411` once locally on Windows. Part 2
on the bench.

## Part 2 — bench (`/bench-run`, after 10b1's)

The user holds the F411's BOOT0 button when the bench case asks (D-48). The
F411 is powered without a USB data connection from ROM entry on.

- **B0** flash the main (H723) and the F411 with this branch's images; wire
  the S3 aux's EN to a free H723 pin; check that the configured `boot0` pin,
  left unconnected, goes high only during a recovery.
- **B1 SPI:** erase the F411's bootloader, recover it from the host, then
  install an app with the normal update; cyclic returns. Record the time.
- **B2 I2C:** the same at 400 kHz with the S3 aux at 0x28 held in reset
  meanwhile and cyclic again afterwards.
- **B3 Failures:** BOOT0 not held (error Rom, everything released); a
  recovery aborted after the erase, then a new one that succeeds.
- **B4 Timing:** loop execution time, overruns and stacks during a recovery.

## Exit criteria

- An F411 with an erased bootloader is recovered from the host over SPI and
  over I2C, on vdev and in native tests, and on the bench.
- No failed or interrupted recovery leaves BOOT0 high, another aux held in
  reset, or an aux that a new recovery can't reach.
- ARM is refused from RECOVER until the aux is cyclic again.
