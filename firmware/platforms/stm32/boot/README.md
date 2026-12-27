# STM32 boot contract

The rules a loader and its app share across a reset: the retained handoff
record, the decisions made from it, and the checks both sides must agree on.
Pure C++20 (`drivelink_stm32_boot`, namespace `stm32_boot`), without CMSIS,
LL, FreeRTOS or OS headers, so the native tests run the same code as the
images. The H723 loader and app use all of it; the aux F411 uses the vector
check and the shared clock checks.

## Source map

| Header ([`include/stm32_boot/`](include/stm32_boot/)) | Holds |
|---|---|
| [`handoff.hpp`](include/stm32_boot/handoff.hpp) | `HandoffBlock`, its versions, CRC, publication and recovery |
| [`boot_policy.hpp`](include/stm32_boot/boot_policy.hpp) | Early-boot and loader decisions, startup guard, engine guard, DFU window, reboot and crash records |
| [`loader_descriptor.hpp`](include/stm32_boot/loader_descriptor.hpp) | The loader descriptor and the boot ABI check |
| [`app_vector.hpp`](include/stm32_boot/app_vector.hpp) | `isValidAppVectorTable()` |
| [`clock_plan.hpp`](include/stm32_boot/clock_plan.hpp) | `H723ClockPlan` with its compile-time checks, `deriveH723FlashTiming()` |
| [`clock_plan_checks.hpp`](include/stm32_boot/clock_plan_checks.hpp) | Divider and timer-clock checks shared with the F411's plan |
| [`led_code.hpp`](include/stm32_boot/led_code.hpp) | `LedCode`, its blink patterns and `ledCodeForCrash()` |
| [`timer_sample.hpp`](include/stm32_boot/timer_sample.hpp) | A timer count extended with its pending wrap, used by the `core_os` clock |

## Handoff record

`HandoffBlock` is 256 bytes of 32-bit words. The target places it in retained
RAM; [`cortex_m7/`](../cortex_m7/README.md) does the durable writes.

- A valid block has the magic `DLH7`, a version of 1 or more, a whole-word
  `size` that covers its version's fields, and a CRC-32 (zlib) over `size`
  bytes without the CRC word itself.
- The versions only append fields:

  | Version | Adds | Size (bytes) |
  |---|---|---|
  | 1 | DFU request, reset flags, crash registers | 72 |
  | 2 | Startup guard: `early_pending`, `early_failures` | 80 |
  | 3 | Boot policy: boot sequence, reset intent, boot flags | 96 |
  | 4 | Name of the starved task, bench starve word | 116 |
  | 5 | ELF SHA-256 of the running and of the crashed image (multi_controller/D-116) | 180 |

- The `upgradeHandoffTo*()` functions extend a valid older block with zeros
  and start an empty one when the block is invalid. A newer version keeps its
  number and its trailing fields.
- **Publication order** (`publishHandoff()`): copy a valid primary to the
  backup, write the backup marker, clear the primary's magic, write the rest
  of the primary, write its magic last. Each write must be durable before the
  next one starts.
- **Recovery** (`recoverHandoff()`): a valid primary always wins. The backup
  is read only when its marker is present, so memory that was never written
  since power-on is not read.
- The loader owns the update-engine, hold, DFU-window and resume bits of
  `boot_flags`. The app never sets them.

## Early boot

`evaluateEarlyBoot()` runs before `.data` and `.bss` are initialized, so it
must not use mutable global or static state.

| Condition, in this order | Action |
|---|---|
| Entered without a reset (a ROM `Go`) | `NormalizeReset`: clear the DFU request and the startup guard, then reset |
| Power-on or brown-out, or an invalid record | `Continue` with an empty record |
| DFU request, or a pin reset inside the DFU window | `EnterRomDfu`, with the request and the guard cleared |
| Anything else | `Continue` |

The DFU window mark is cleared on every boot, so it lasts one boot at most.

## Startup guard

`evaluateLoaderBoot()` decides whether the loader launches the app.

- A launch sets `early_pending` and advances the boot sequence. The app clears
  the guard with `markStartupHealthy()` once its startup is healthy.
- A watchdog reset, or a software reset that was not intentional, with
  `early_pending` set counts one failure. At `kEarlyFailureLimit` (3) the
  loader holds with the LED code of the retained crash.
- A power-on, brown-out, pin reset, ROM `Go` or an intentional reboot that
  asks for it clears the count. `prepareIntentionalReboot(block, false)`
  keeps it.
- `clearStartupGuard()` is for a loader that has just changed the image; call
  it before `evaluateLoaderBoot()`.
- Crash history survives all of these except a power-on or brown-out. A
  supervisor's watchdog record is provisional: the loader drops it unless a
  watchdog reset followed.
- A launch clears the app's ELF identity. A crash before the app publishes its
  own records zero, not the previous image's.

## Loader engine, hold and DFU window

- `beginLoaderEngine()` marks the update engine as running and counts the
  consecutive boots that a fault or watchdog reset cut short inside it. It
  returns false at `kLoaderEngineFaultLimit` (2): the loader then holds
  instead of running the engine. A power-on, a pin reset or a finished engine
  clears the count. Write the block to retained RAM before running the engine.
- `markLoaderHold()` comes before a recovery hold, also written first. A pin
  reset out of a hold makes `openDfuWindow()` return true: show the
  DFU arming pattern for `kDfuWindowMs` (500 ms), then call
  `closeDfuWindow()`. A second pin reset inside the window enters ROM DFU
  (multi_controller/D-150).
- `isExternalPinReset()` needs the pin flag alone, because the reset status
  register sets it on every reset.
- `setLoaderResume()` records the update phase and 128 KB sector that a boot
  resumed; the app reports it (multi_controller/D-154).

## Loader descriptor

Twelve bytes at a fixed offset in the loader's sector: the magic `DLLOADR\n`,
the format (1), the boot ABI and two zero bytes. Readers check only the magic,
a nonzero format and the ABI, and a later format keeps the first ten bytes. No
descriptor reads as ABI 0, older than every app.
[Loader and app pairing](../../../targets/stm32h723/README.md#loader-and-app-pairing)
says when to raise the ABI.

## Other checks

- **Vector table:** the initial stack pointer is 8-byte aligned, above the
  start of a given RAM range and at most its end; the reset vector has the
  Thumb bit and lies in the app's flash.
- **Clock plan:** `validateH723ClockPlan()` is `constexpr` and returns a
  `ClockError`. It checks the HSE and PLL ranges, bus dividers, the frequency
  limits of the voltage scale, an exact 48 MHz USB clock and nonzero kernel
  clocks. It refuses the I2S_CKIN and per_ck kernel sources and doesn't model
  the LSE.
- **LED patterns:** a numbered code blinks 150 ms on and 150 ms off, then
  pauses 1100 ms. The codes and the steady patterns are in the
  [H723 README](../../../targets/stm32h723/README.md#led-pe3--key-pc13).

## Tests

Native: `firmware/test/native/tests/test_stm32_boot.cpp` (record, policy,
vector, clock plan, LED, descriptor), `test_stm32_boot_record.cpp` (every field
of the record through a crash, a clear and an upgrade, and each LED pattern),
`test_stm32_diagnostics.cpp` (the crash report built from the record) and `test_stm32_timing.cpp`. A new source also
joins `firmware/test/native/CMakeLists.txt`.
