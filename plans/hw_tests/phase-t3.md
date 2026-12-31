# T3 — ST-Link

[Roadmap](roadmap.md#t3--st-link) · [Design §9](design.md#9-st-link) · Decisions D-3, D-13, D-24,
D-27, D-51, D-61 to D-63, D-94.

## Steps

1. **Shared SWD module,** `host/test/bench/swd.py`, from `Stm32SwdReader`.
   - It goes through the probes by index, takes the chip's device ID from the connection, reads the
     96-bit ID twice and compares it with the inventory's `device_id`. No match, no connection
     that writes.
   - The search holds the locks of all STM32 boards of the inventory. The locks of the others are
     released once the probe is found. The ID is read again directly before a write.
   - Only listed commands and the flash ranges of the board's memory map are allowed. Option bytes,
     read protection and mass erase have no way through (D-13).
   - With a supply declared on any board, every connection is refused without `--allow-powered`
     (D-51, D-63).
   Tests: `host/test/bench/tests/test_swd.py` with a fake programmer: equal serials, a wrong and an
   unknown board, a moved probe, shifted reads, a locked board, a supply, each refused command.
2. **`bench_fw.py f411` over ST-Link** by default; `--dfu` selects the ROM route, and `--serial` and
   `--port` go with it. The flash prompts of `aux_hil_bench.py` name `--dfu` (D-62).
   Tests: `tools/tests/test_bench_fw.py`, `host/test/test_aux_hil_bench.py`.
3. **H723 rescue** as the last step of `hil.py recover`, after USB, ROM DFU and the fixture (D-61).
   The run folder keeps the loader too. The loader holds after three failed starts, also through a
   debugger's reset, so the rescue invalidates the boot record in SRAM4 after the dump. The normal
   restore then checks image, layout and disarm.
   Tests: `tools/tests/hil/test_runner.py`: each route failing in turn, a run folder without a
   loader, an interrupted rescue, a board that nothing changed.
4. **Dump** when an H723 stops answering: fault registers, reset flags and boot record, then PC, LR,
   SP and PSR from a halted core. The runner takes it before the restore, `recover` before a rescue.
   A dump that fails is noted and fails nothing.
   Tests: decoding of a made-up record, no probe, a busy lock.
5. **`pin_drive_bench.py` uses the module.** `--stlink-sn`, `--main-stlink-sn` and
   `--aux-stlink-sn` go.
   Tests: `host/test/test_pin_drive_bench.py`.
6. **`host/test/swd_bench.py`:** probes, read and flash cycles over speed, and the halt check, so that
   the measurements can be repeated.
   Tests: `host/test/test_swd_bench.py`.
7. **Docs:** `docs/bench.md` (wiring, rules, routes, recovery), the bench library's README, the target
   READMEs, the inventory template.

## Gate

The affected CI jobs; no `ci:full`.

## Bench (Part 2, `/bench-run`)

Changed on 2026-12-31 for one ST-Link (D-94). It starts on the H723, moves to the F411 once and stays there. The H723
keeps its fixture wiring; nothing else is connected, and no supply. `docs/bench.md` has the wiring rules.

**Visit 1: the ST-Link on the H723.** User: wire SWDIO, SWCLK and GND.

- **B0:** list the probe and find the H723 through it. Record serial, firmware, USB location and wired lines (M1, M2).
  Read its pin drive registers with `pin_drive_bench.py read-regs --mcu h723`.
- **B1:** reads and flash cycles at 4000, 1800, 950, 240 and 25 kHz, then 20 flash and verify cycles without an error
  at the chosen speed (M3).
- **B2:** halt the board for 10 s with CubeProgrammer and with OpenOCD. Record the reset flags and the DBGMCU freeze
  bits before, after the detach, after a software reset and after a power cycle (M4; RM0468, RM0383).
- **B3:** refused, with nothing written: `bench_fw.py f411`, whose board has no probe; a search while the F411's lock is
  held; any connection with a supply declared in a copy of the inventory.
- **B4:** an H723 held in its loader, with the recovery record of an unwired run, is rescued by `hil.py recover h723` and
  passes the unwired groups with its layout. Withdraw the confirmation of the fixture's harness first and run it
  without a terminal, so that the double NRST doesn't answer first. The harness stays declared as wired. Compare the
  programmer's `-coreReg` output with what the dump made of it.

**Visit 2: the ST-Link on the F411.** User: move the three wires, and plug the F411 into USB.

- **B5:** B0 to B2 on the F411, with `--mcu f411`. The module gets one read and one write speed, which both boards pass.
- **B6:** `swd_bench.py observe --board h723` is refused and names the wiring.
- **B7:** one ROM DFU flash of the F411 (`--dfu`), with BOOT0 and NRST by hand, then `bench_fw.py f411` over ST-Link.

**On both mains, with the probe on either board:**

- **B8:** the cases that `hil.py list --changed` selects, because the runner and the board adapter changed. The wired
  ones need the harness confirmed.

Only if the user wires it: the probe's NRST beside the fixture, also while the probe restarts (M5).

Two probes at once are the open check [stlink-two-probes](../hardware-checks/stlink-two-probes.md).

## Exit criteria

- B0 to B8 pass, and the speeds in the module are the measured ones.
- No committed code picks a probe by its serial number, or assumes that there is only one.
- `docs/bench.md` says how the boards are wired, what is refused, and what a halt does to the
  watchdog with each tool.
