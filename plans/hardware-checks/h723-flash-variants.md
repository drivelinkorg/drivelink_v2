---
title: H723 with the other NOR part, a blank NOR and a hardware IWDG
boards: h723
needs: other-board
---

Only the first item needs another board.

## Run

Ask first for each: the blank-NOR first format wipes the saved layout, and the
hardware-IWDG boot needs an option-byte change.

- the second flash variant, on a board that carries the other part;
- the first format of a blank NOR;
- a boot with the IWDG started by the option bytes.

## Pass

The board boots, formats or mounts its storage, saves and reloads a layout, and
runs the normal app past the watchdog period. The option bytes are restored.
