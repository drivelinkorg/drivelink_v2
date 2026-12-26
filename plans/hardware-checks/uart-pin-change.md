---
title: UART pin trial with the wires moved, through the CLI, the GUI and the agent
boards: esp32s3
needs: uart-adapter
phase: hil_automation:D
---

Disconnect the CH343's TX drive first, so the adapter and the CH343 never drive
the same pin (or use a board with alternate UART headers). Use one jumper-wired adapter for all three client paths and restore the original
link between them. [Link recovery](../../docs/bench.md#link-trial).

## Run

Move UART wires during the 120 s pin trial: stage `link.tx_pin` / `link.rx_pin` (e.g., 17/18) via `drivelink-cli` (`set 0:0:49=17 0:0:50=18`, `save`, `reboot`, move wires, `link-confirm`) and through the GUI Device settings card (direct and through `drivelink-agent`), then restore to TX 43 / RX 44 the same way

Move TX/RX to the new GPIOs within the 120 s trial window. Check auto-detection and confirmation on the new pins, persistence after a power cycle and restoration to GPIO43/44.

## Pass

`link-confirm` / GUI reports `Confirmed`, `get 0:0:49 0:0:50` reads 17/18 after a reset, then restores cleanly to 921600 on 43/44
