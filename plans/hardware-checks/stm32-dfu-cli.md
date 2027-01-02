---
title: STM32 boards in DFU on a clean Windows and on Ubuntu
boards: h723, f411
phase: distribution:DU12
---

DU7b ran the CLI only on a Windows PC that once had ST's software, from an administrator's account. The supplies are off. Afterwards each board gets its
firmware back.

## Run

1. **A Windows 11 PC that never had ST's software.** Put a board into its USB loader, then `drivelink-cli firmware find` and
   `firmware recover --port dfu --image IMAGE --file PACKAGE --trust-file --yes`. Repeat with the other board.
2. **A standard Windows account.** The same on a board that has no driver yet: decline the administrator prompt once, then give an administrator's
   password.
3. **Ubuntu.** With the `.deb` installed, as the user at the PC: `find`, `recover` of both boards, `install --cable` of the H723.
4. **The cable.** Pull it while the app is written, plug the board in again in its USB loader, and run `recover` without `--image`. Both boards.

## Pass

- `find` says that the board has no driver, and after the step the installation goes on by itself. No certificate is added to the PC.
- Declining ends with `driver`, and nothing is written.
- On Ubuntu no command needs `sudo`.
- After the pulled cable `find` shows the unfinished installation, and `recover` completes it.
