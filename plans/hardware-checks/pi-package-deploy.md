---
title: Agent and CLI packages on the Pi, with a reboot
boards: esp32s3
needs: pi
---

Wiring and order: [Pi checks](README.md#pi-uart-and-packages).

## Run

On the Pi 5 with Ubuntu 26.04 arm64, run `sudo python3 host/test/deploy_check.py --debs <dir with arm64 drivelink-cli and drivelink-agent .debs> --phase install --endpoint serial:///dev/ttyAMA0 --bind 0.0.0.0` (or `--endpoint auto` if it selects GPIO UART). Run `sudo reboot`, then repeat the deployment command with `--phase after-reboot`. Use the printed token and device `check` for [Windows discovery](pi-agent-discovery.md). Use the installed CLI with the agent stopped for [clock stability](pi-uart-clock.md). Repeat the deployment command with `--phase remove` after the dependent checks.

This covers the arm64 packages, the service as `drivelink` under its hardening on a real UART, `--list-ports` naming the UART, an upgrade that leaves the MainPID alone, the service after a reboot, a LAN bind found by the GUI

## Pass

Every phase prints PASS. The enabled service initially has no devices. The configured device comes online through the agent, and `info` and `status` succeed with the device disarmed. The upgrade leaves MainPID unchanged. The enabled service and device are online after reboot. Remove keeps `/etc/drivelink`. Purge deletes it and the service user.
