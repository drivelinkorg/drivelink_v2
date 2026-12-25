# X5 — STM32 platform and the H723 target

Agreed on 2026-12-26. The [roadmap](roadmap.md#x5--stm32-platform-and-the-h723-target)
gives the area, and design §11 and the roadmap's "Every reduction phase" give
the ownership rule. Progress, validation and handoff are in the draft PR.

X5 covers `firmware/platforms/stm32/` and `firmware/targets/stm32h723/`, plus
the two items D-52 gave it: the I2C master groups across the backends and the
decoder pairs in `protocol/src/aux_link/cyclic.cpp`. At `main` `936b441f` the
gate holds 989 groups, 361 of them `existing`, and X5 owns 86 of those.

Decisions taken while planning: D-58 (how far to reduce), D-59 (boot and USB
code), D-60 (where the driver helpers live) and D-61 (all bench runs in Part 2).

Difficulty 6, importance 6. One PR, an estimated 1,500–2,500 changed lines
(the baseline file is written by `dup.py`).

## Rules for this phase

- Behaviour stays the same: register order and values, interrupt latency, crash
  record bytes, boot decisions, USB states and counters, error codes.
- No shims: every caller moves and the old copies are deleted in this PR.
- A copy that stays gets a real category (design §6) and a reason, under D-38.
- No firmware image grows. A reduction that grows one is left out, and the
  category's reason gives the measurement.
- `Master::startSlot()` of the SPI driver, which runs in the interrupt, stays
  as it is.

## Part 1

1. **Drivers.** `stm32_gpio` gets a unit look-up and an interrupt claim table
   (`unit_table.hpp`) and a clock and reset helper that reads every step back
   (`unit_clock.hpp`). The I2C, SPI, USART and TIM drivers use them with the
   existing `IrqMask` and `enableIrq()`, and their own copies go. `setOutput()`
   and `setOpenDrain()` share one body. Tests: the I2C, SPI, USART, TIM (H7 and
   F4) and slave driver tests, and new cases for the claim table.
2. **Boot.** `stm32_boot` gets one startup-guard clear and one crash-record
   write, and tables for the flash wait states and the steady LED patterns. The
   loader's hold and the vector jump share one interrupt shutdown. The H7 flash
   driver's range check is shared. Tests: the boot, timing and flash tests, and a
   new byte-for-byte check of recorded and cleared crash blocks.
3. **USB.** Suspend and event-queue overflow in `UsbLifecycle` share one restart
   request. Tests: the `UsbLifecycle` tests.
4. **Target and adapters.** The H723's clock maps become compile-time tables, the
   two LED loops share one K1 key-hold helper, and `pins.cpp` has one pin
   look-up, which the I2C and SPI bus masters use. Tests: the TIM driver tests
   and new pin look-up cases.
5. **Aux link decoders** ([#450](https://github.com/drivelinkorg/drivelink_v2/issues/450)).
   Measure shared templates for the decoder pairs at `-Os` in the S3 main, S3 aux,
   H723 and F411 images. Share them if no image grows; otherwise the entries keep
   `disproportionate-cost` with the new numbers. Tests: the aux link protocol
   tests.
6. **Baseline and docs.** `python tools/dup.py update`, then a category and a
   reason for every X5 group that stays; the READMEs, the roadmap, and the image
   sizes before and after.

The four I2C master implementations (ESP-IDF, STM32, vdev's simulator and the
native fake) stay `independent-implementation`, with the reason (D-58).

## Part 2 (bench, the bench PC)

Run with `/bench-run` on the final code, after `main` is merged in (D-61).

- **B0.** Boards and wiring identified, the shared lock held, configurations saved.
- **B1.** H723: install the new bootloader and app, then the `bare` suite, the USB
  reconnect smoke and the NOR, KV and timer self-test.
- **B2.** H723: the `recovery` suite through the fixture.
- **B3.** H723: the UART host link.
- **B4.** H723 with the F411 aux, the F411 with its new bootloader and app: `bare`,
  `steady`, `boot`, `hold` and `update`, on SPI and on I2C.
- **B5.** Only if step 5 changes the decoders: the ESP32-S3 link smoke, and
  `steady` on the H723 with the S3 aux.
- **B6.** Boards restored, hardware log, board state.

## Gate and exit criteria

- The affected checks in CI. No `ci:full`.
- The `dup` gate passes with no `existing` group left that X5 owns. Every
  near-miss or semantic group in the area that scores 5 or more is reduced, or
  the PR says why it stays.
- The H723 app and loader, and the F411 app and both bootloaders, are no larger
  than before; the S3 and S3 aux images too if step 5 changes the decoders.
- The Part 2 runs pass.

## Overlap

Two draft PRs touch the same files:
[#475](https://github.com/drivelinkorg/drivelink_v2/pull/475) (warnings) and
[#474](https://github.com/drivelinkorg/drivelink_v2/pull/474) (firmware layers).
Neither blocks X5. Whichever merges later takes `main` in, and X5 then
regenerates its baseline and measures the sizes again on the merged base.
