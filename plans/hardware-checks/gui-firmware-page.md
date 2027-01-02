---
title: Firmware page installs on real boards
boards: esp32s3, h723, f411
phase: distribution:DU12
---

The GUI tests install on vdev. This is the same way on boards, with no motor or driver supply connected.

## Run

1. Connect `drivelink-gui` to an ESP32-S3, then to an H723, each with an F411 aux on its link, open Firmware and install another version
   with the backup on. STM32 packages come from a test index as long as the public channels leave them out.
2. On both, open the tab Files and install a package on the aux alone, then a single image (`.bin`) on the main alone.
3. Change a setting and save it, then restore the backup of step 1 with "Restore a backup…", and restart the device.
4. Repeat step 1 on an ESP32-S3 on the released v0.3.2, from the card that Connect shows for it.

## Pass

- The main and the aux run the chosen version, and the GUI is connected again without help.
- The backup file exists and holds the configuration of before.
- Step 2 changes only the controller whose file was chosen.
- Step 3 shows the changed setting as the only difference, and choosing the file again after the restart shows none.
- From v0.3.2, Keep keeps the new firmware through a reboot, and Go back gives v0.3.2 again.
