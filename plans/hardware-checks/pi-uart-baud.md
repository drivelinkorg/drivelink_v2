---
title: Baud trials on the Pi's GPIO UART
boards: esp32s3
needs: pi
---

Wiring and order: [Pi checks](README.md#pi-uart-and-packages).

## Run

On the Pi 5 over `/dev/ttyAMA0` (or `/dev/serial0`), with normal firmware and `drivelink-agent` using `"baud": "auto"`: test every baud rate the Pi UART supports through `drivelink-cli` (`set 0:0:48=<rate>`, `save`, `reboot`, `link-confirm`), through `drivelink-agent` (auto-confirm on reconnect), and an unconfirmed trial reverting after 30 s. Restore 921600 on GPIO43/44.

Auto-baud detection on `/dev/ttyAMA0`, baud trials and confirmation through CLI and `drivelink-agent`, unconfirmed revert

## Pass

Every supported rate confirms and survives reset. An unconfirmed trial reverts to 921600 within 30 s. The agent keeps the detected rate, and the link returns to 921600 on GPIO43/44 at the end.
