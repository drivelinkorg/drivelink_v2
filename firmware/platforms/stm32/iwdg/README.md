# STM32 independent watchdog

`stm32_iwdg` starts and feeds the family's independent watchdog: `IWDG1` on
the H7 and `IWDG` on the F4, named in `src/family/<family>/iwdg_family.hpp`.
The target sets `DRIVELINK_STM32_FAMILY` (`h7` or `f4`) before adding this
directory; `src/iwdg.cpp` is common and uses ST's LL, which is the same on
both families.

- `settingFor(timeout_ms, lsi_max_hz)` (`iwdg_math.hpp`, pure) picks the
  smallest prescaler (/4../256) whose 12-bit reload holds the timeout. It
  counts at the fastest LSI the datasheet allows, so the real timeout is
  never shorter than asked; `timeoutUs()` gives the timeout at any LSI.
  A target checks its setting at compile time.
- `start(setting)` enables the IWDG, waits (bounded) for any pending
  bootloader register update (`PVU`/`RVU`, such as F4 ROM DFU's `/256`
  prescaler write) to clear once LSI runs, writes the prescaler and reload,
  waits (bounded) for them to reach the IWDG and reloads the counter. Once
  started, only a reset stops it.
- `feed()` reloads the counter; safe from any context.

The H723's loader keeps its own start (its option-byte and window handling
in `targets/stm32h723/bootloader/main.cpp`); the H723 app's watchdog
supervisor (`core_os/src/watchdog.cpp`) feeds through `feed()`. The F411
starts and feeds through this library.

Native tests: `firmware/test/native/tests/test_stm32_iwdg_math.cpp`.
