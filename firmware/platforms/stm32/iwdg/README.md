# STM32 independent watchdog

`stm32_iwdg` starts and feeds the family's independent watchdog: `IWDG1` on the
H7 and `IWDG` on the F4, named in `src/family/<family>/iwdg_family.hpp`
([Families](../README.md#families)). [`src/iwdg.cpp`](src/iwdg.cpp) is common
and uses ST's LL, which is the same on both.

## Contract

- `settingFor(timeout_ms, lsi_max_hz)`
  ([`iwdg_math.hpp`](include/stm32_iwdg/iwdg_math.hpp), pure) picks the smallest
  prescaler (/4 to /256) whose 12-bit reload holds the timeout.
  - It counts at the fastest LSI the datasheet allows, so the real timeout is
    never shorter than asked. `timeoutUs()` gives the timeout at any LSI.
  - It returns nothing for a timeout of zero or one too long to count. A target
    checks its setting at compile time.
- `start(setting)`:
  1. enables the IWDG;
  2. waits (bounded) for a register update a bootloader left pending
     (`PVU`/`RVU`, such as the F4 ROM DFU's `/256` prescaler write) to clear
     once the LSI runs;
  3. writes the prescaler and reload and waits (bounded) until they reach the
     IWDG;
  4. reloads the counter.

  It returns false if either wait runs out. The IWDG is enabled by then, and
  only a reset stops it.
- `feed()` reloads the counter and is safe from any context.

## Users

- The H723's loader has a start of its own, for its option-byte and window
  handling
  ([`bootloader/main.cpp`](../../../targets/stm32h723/bootloader/main.cpp)). The
  H723 app's [supervisor](../core_os/README.md#watchdog-supervision) feeds
  through `feed()`.
- The F411 starts and feeds through this library.

## Tests

`firmware/test/native/tests/test_stm32_iwdg_math.cpp`.
