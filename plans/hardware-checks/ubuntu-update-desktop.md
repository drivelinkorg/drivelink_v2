---
title: DriveLink updates itself on an Ubuntu desktop
boards: esp32s3
needs: ubuntu-desktop
phase: distribution:DU12
---

CI updates the packages in containers, where the password prompt is in a terminal and no window runs. This is the same on a desktop, on 26.04
(24.04 has no GUI package). No motor or driver supply is connected.

## Run

1. Install an older version of the Main channel with its GUI, CLI and agent. The agent runs as a service and serves a vdev or a second board.
2. Connect the GUI to the ESP32-S3 over USB, with `--endpoint` on its command line. In Settings, install the newer version. Close the password window once, and give
   the right password the second time.
3. Keep a second GUI window open during the installation.
4. Go back to the version before, then run `sudo apt update && sudo apt upgrade`.
5. In a terminal on the desktop, run `drivelink-cli app source release`.
6. Use the button for apt's channel, and the system's own update window afterwards.

## Pass

- The password window names DriveLink and what it will do. Closing it changes nothing, and Settings says why.
- The board is disconnected before the password window opens. The window comes back by itself in the new version, with the same endpoint.
- The command asks for the password in its terminal, and no window opens.
- The second window goes on working. The agent keeps its client and its process, and the new window says how to restart it.
- After going back, apt leaves DriveLink at that version.
- The system's updates show the source and no warning about it.
