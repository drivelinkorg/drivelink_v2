---
title: Two ST-Links connected at once
boards: h723, f411
needs: second-st-link
phase: hw_tests:T19
---

The bench has one ST-Link (hw_tests/D-94). The search for a board's probe is tested with two probes of one serial
number only against a fake programmer.

## Run

Wire one ST-Link to the H723 and one to the F411 ([rules](../../docs/bench.md#st-link)): SWDIO, SWCLK and GND. No
motor or driver supply.

1. `python host/test/swd_bench.py probes`. Then swap the two USB plugs and run it again.
2. `python host/test/swd_bench.py reads --board h723`, then the same for `f411`.
3. `python tools/bench_fw.py f411`, then `python host/test/swd_bench.py flash` with 20 cycles on each board at the
   speed that `bench/swd.py` uses.
4. `python host/test/swd_bench.py observe` for each board while the other board's probe is unplugged.
5. The debug entries of T19, once they exist, for both boards at the same time. Until then
   `swd_bench.py halt --tool openocd` refuses two probes.

## Pass

1. Both probes are listed, and each board is found by its unique ID, before and after the swap.
2. No failed read. Wrong single reads are no more frequent than with one probe.
3. Every write goes to the board that was named and verifies. The other board keeps running, with the same boot
   count.
4. The board whose probe is left is found. For the other one the command names the wiring and writes nothing.
5. Each entry halts its own board and not the other. This part stays open until T19.
