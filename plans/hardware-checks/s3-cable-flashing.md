---
title: Cable flashing of an S3 aux, on Ubuntu, and with the buttons
boards: esp32s3, s3-aux
phase: distribution:DU12
---

DU6 flashed only the main S3, on Windows and with the automatic reset. The supplies are off. Note the firmware and the configuration of each board first, and
restore them afterwards.

## Run

1. **The aux.** With its USB-UART port on the PC: `drivelink-cli firmware find --port PORT`, then `firmware recover --port PORT --image s3aux_spi --yes` with
   `--version` of its main. Afterwards wire it to the main and read `link.aux`.
2. **Ubuntu.** As a user in the group that owns the port: `find`, `recover` and `install --cable` on the main S3. Then `find` while another program has the
   port open, such as `drivelink-agent`.
3. **The cable.** Pull it while the app is written, plug it in, and run `recover` again. On Windows and on Ubuntu.
4. **The buttons.** On the S3's own USB port, which has no automatic reset here: follow what `recover --yes` asks for.

## Pass

- `find` names the chip, the MAC, the flash and the PSRAM of each board.
- The aux starts, and the main shows its version.
- On Ubuntu a port in use ends with `port` and says so, and the board isn't reset.
- The pulled cable ends with `port`, `find` shows the unfinished installation, and `recover` completes it.
- With the buttons the installation ends well, and the text on the screen was enough to do it.
