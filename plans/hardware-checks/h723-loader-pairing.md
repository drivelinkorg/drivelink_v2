---
title: H723 loader and app pairing (boot ABI 1)
boards: h723
phase: hw_tests:T13b
---

## Run

Unloaded and pinless; each flash needs approval
([pairing](../../firmware/targets/stm32h723/README.md#loader-and-app-pairing)). Use
a loader build from before boot ABI 1 for the first and last step.

1. With the old loader on the board, run
   `bench_fw.py h723 --app-only --via-port COMn --dfu`.
2. Run `bench_fw.py h723 --erase`, then the app-only command again.
3. Write the old loader (`--loader-only --erase`) and a new app with
   `STM32_Programmer_CLI`, app only. Afterwards flash both images.

## Pass

1. It reads `0x08000400` over ROM DFU, refuses with "no loader descriptor", writes
   nothing and leaves the board in ROM DFU, so step 2 needs no K1.
2. The app-only command reads boot ABI 1, writes the app, and the heartbeat runs.
3. The app holds on 15 blinks for at least 30 s without a reset or the 8-blink
   hold, and K1 for 2 s reaches ROM DFU.
