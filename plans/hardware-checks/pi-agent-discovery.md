---
title: The Windows GUI finds the Pi agent
boards: esp32s3
needs: pi
---

Wiring and order: [Pi checks](README.md#pi-uart-and-packages).

## Run

In PowerShell, substitute the binary path and hardware-specific values. Advertise the LAN-bound Pi agent as `robot-pi` and use the deployment check's token and device. Also run `drivelink-cli agent-browse` and check the Agent tab by hand. Mirrored WSL found the agent from WSL, while `benchDiscovery` on the same PC ended in "not found" as expected. [Discovery bench notes](../../docs/bench.md#finding-the-agent-mdns)

```powershell
$env:DRIVELINK_GUI_BENCH_DISCOVER = 'robot-pi'
$env:DRIVELINK_GUI_BENCH_TOKEN = '<token>'
$env:DRIVELINK_GUI_BENCH_DEVICE = '<alias>'
& '<path to gui_remote_tests.exe>' benchDiscovery
```

The Windows GUI discovers the agent's instance, address and version, lists its devices with the token and connects as an observer. Check that `systemctl stop` sends the goodbye that removes the agent. Turning discovery off in Settings stops browsing.

## Pass

The GUI finds the agent within 10 s with protocol 3. The device list answers and the GUI connects with no command groups. The agent disappears within two rounds of stopping.
