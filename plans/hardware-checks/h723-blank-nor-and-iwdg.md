---
title: H723 with a blank NOR, and with a hardware IWDG
boards: h723
---

Ask first for each: the first format wipes the saved layout, and the hardware-IWDG
boot needs an option-byte change. Record the layout and the option bytes before.

## Run

- The first format of a blank NOR.
- A boot with the IWDG started by the option bytes.

## Pass

The board formats and mounts its storage, saves and reloads a layout, and runs the
normal app past the watchdog period. The option bytes and the layout are restored.
