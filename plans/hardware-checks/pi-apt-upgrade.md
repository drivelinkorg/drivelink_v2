---
title: Published apt install and upgrade on the Pi
boards: esp32s3
needs: pi
---

Wiring and order: [Pi checks](README.md#pi-uart-and-packages). The upgrade needs a second published release.

## Run

On the Pi 5 (Ubuntu 26.04 arm64) with DriveLink packages absent, run `sudo python3 host/test/apt_repo_smoke.py --url https://drivelinkorg.github.io/drivelink_v2 --phase install`. Keep that installation and, once a newer release is published, repeat with `--phase upgrade`.

Check the HTTPS key download and printed fingerprint, the deb822 source for the Pi's codename, and `apt install` of the release's arm64 agent and CLI. Check service state after installation and continuity during `apt upgrade`.

## Pass

Every install step prints PASS. The fingerprint matches `packaging/apt/FINGERPRINT` and `systemctl is-active drivelink-agent` reports active. During upgrade, both versions increase, MainPID is unchanged and the restart notice prints.
