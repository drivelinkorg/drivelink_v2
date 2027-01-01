---
title: ST-Link rescue of an H723 without its loader
boards: h723
phase: hw_tests:T13b
---

`hil.py recover` writes the saved loader only when the board's own is missing or too old for the app (hw_tests/D-61).
In T3 the board still had its loader, so the rescue wrote the app alone. The write of the loader is tested only
against a fake programmer.

## Run

Unloaded, with no motor or driver supply. Wire the ST-Link to the H723 ([rules](../../docs/bench.md#st-link)). Keep
BOOT0 and NRST within reach: ROM DFU is the way back if the probe fails.

1. Start `python tools/hil.py run h723` on unwired cases and kill the runner during a case, so that a recovery record
   stays that names a write.
2. Erase the loader's sector and nothing else, with `bench.swd.open_probe('h723')` and `Probe.erase_sectors(0, 0)`.
3. Run `python tools/hil.py recover h723`.
4. Repeat steps 1 and 2. Start the recovery and pull the ST-Link's USB plug while it writes. Plug it in again and
   recover once more.

## Pass

1. After step 2 the board has neither a CDC port nor a ROM DFU device.
2. The rescue saves its register dump, says that it wrote the loader and the app, and `recovery-result.json` has
   `loader_written: true`. Image, layout and disarm verify, and the record is cleared.
3. The cut recovery fails and keeps its record. The next one writes the loader again, also when the descriptor on the
   board already reads well, and ends as in 2.
4. The board starts by itself after a power cycle.
