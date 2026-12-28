---
title: A real power cut during an H723 install
boards: h723
phase: hw_tests:T13b
---

The fixture covers the same points with NRST; a cut supply stays manual.

## Run

Unplug USB during an install, once during the backup copy and once during the
internal programming ([steps](../../docs/bench.md#ota-install-power-cuts-and-dfu-recovery)).
Unloaded and pinless.

## Pass

Each next boot shows the install pattern again and ends on the new image, pending
confirmation.
