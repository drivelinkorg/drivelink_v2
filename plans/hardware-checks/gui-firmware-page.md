---
title: Firmware page installs on real boards
boards: esp32s3, h723, f411
phase: distribution:DU12
---

The GUI tests install on vdev. This is the same way on boards, with no motor or driver supply connected.

## Run

1. Connect `drivelink-gui` to an ESP32-S3, then to an H723, each with an F411 aux on its link, open Firmware and install another version
   with the backup on. STM32 packages come from a test index as long as the public channels leave them out.
2. Repeat on an ESP32-S3 on the released v0.3.2, from the card that Connect shows for it.

## Pass

- The main and the aux run the chosen version, and the GUI is connected again without help.
- The backup file exists and holds the configuration of before.
- From v0.3.2, Keep keeps the new firmware through a reboot, and Go back gives v0.3.2 again.
