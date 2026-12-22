# Aux controller rules

These add to the root rules. The design is
[plans/aux_controller/design.md](../plans/aux_controller/design.md); the wire
contract is [docs/protocol/aux-link.md](../docs/protocol/aux-link.md).

- Nothing in the repo may be named `aux` (with or without an extension):
  Windows reserves the name. Use `aux_common`, `aux_controller` and the like.
- `common/` and `bootloader/` are pure C++20 without compiler
  extensions: no IDF, HAL, RTOS or OS headers, logging, clocks, exceptions or
  RTTI. The caller passes time in. No allocation; every call is bounded. Calls
  that only write outputs may run in an interrupt; calls that open or close
  channels through `Hal` run where the target allows that (the common README
  names which). One context calls an object at a time: the target serializes.
- Hardware goes through the virtual `Hal` (`common/include/drivelink/aux_common/hal.hpp`);
  targets implement it under `targets/<mcu>/`. A target keeps its pure parts
  (board files, helpers) apart from its SDK code so `test/native/` tests them;
  the S3 target's rules are in its [README](targets/esp32s3/README.md).
- The link codecs and constants come from `protocol/` (`drivelink::protocol::aux_link`);
  never duplicate them here.
- Every safety rule (watchdog latch, force bits, reversal, driver enable,
  outputs off until configured) is in the [common README](common/README.md).
  Ask before changing one.
- Tests live in `test/native/` (the `aux-native` check). New common sources
  join `common/CMakeLists.txt`, new tests `test/native/CMakeLists.txt`.
- `runtime/` is target-shared but not pure: FreeRTOS, `rtos_util` and
  `core_os::nowUs()` are allowed, and it follows the same real-time rules as
  the S3 target below. Everything platform-specific (wake timer, critical
  section, task watchdog, line sink, interrupt attribute, `BoardIo`) goes
  through its adapters ([runtime README](runtime/README.md)): no IDF or
  STM32 platform header outside `runtime/idf/`, `runtime/stm32/` and the
  targets. Its pure parts
  (the stats formatter, the schedule, the seam Hal) stay testable natively.
- The S3 target (`targets/esp32s3/`, the `aux-s3` check) follows the
  firmware's real-time rules ([firmware/CLAUDE.md](../firmware/CLAUDE.md)):
  no heap, logging or blocking per exchange or in interrupts (channel opens
  and closes at START are the exception the `Hal` allows), interrupt
  code in IRAM, `rtos_util` tasks, committed sdkconfig fragments only.
- The F411 target (`targets/stm32f411/`, the `aux-f411` check) runs the
  aux link over SPI2 or I2C2 (one per image, aux_controller/D-20) on the shared STM32
  platform and the runtime's STM32 adapters, with the S3 target's real-time
  rules: its pure parts are in
  `include/aux_f411/`, its rules in its [README](targets/stm32f411/README.md).
  Its app starts from its own bootloader (`boot_spi` or `boot_i2c`, bare
  metal from SRAM, sectors 0–1) at `0x0800C000`; the bootloader must stay
  inside its 32 KB (aux_controller/D-25, aux_controller/D-29).
