---
title: The r2-xip image and the no-PSRAM fallback
boards: esp32s3
needs: other-board
---

## Run

`python tools/bench_fw.py normal --image r2-xip` on an R2 board (quad PSRAM), and
`--image generic` on a board without PSRAM.

## Pass

Each boots, reports its image in `drivelink-cli info`, keeps a saved layout over a
reboot and passes every unwired case of the normal image. The runner restores r8-xip, so
run them with direct pytest ([HIL harness](../../host/test/hil/README.md#running)).
