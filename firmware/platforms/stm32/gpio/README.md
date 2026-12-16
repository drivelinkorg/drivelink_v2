# STM32 GPIO helper

`stm32_gpio` sets up and drives single pins named by their `hwcaps` STM32
code (port index in the high nibble, pin number in the low nibble). The TIM
driver uses it for timer pins, and the module backends for the DIR output.

- `setAlternate()` hands a pin to a peripheral (push-pull, medium speed,
  the chosen pull). It switches the mode last, so the peripheral's output
  must already sit at its idle level.
- `setOutput()` writes the level through BSRR before switching to output
  mode, so the pin never shows the other level.
- `setAnalog()` returns a pin to its reset state: analog, no pull, high-Z.
- `write()` uses BSRR. It is atomic and safe in any context.

Configuration is a read-modify-write of registers the port's 16 pins share,
so each call masks interrupts (PRIMASK) for a few dozen cycles. That makes
it atomic against other tasks on a single-core MCU. Call it at setup time
only.

The register layout is the same on every STM32 since the F2; only the port
clock differs. `src/gpio_h7.cpp` enables it in RCC `AHB4ENR`. An F4 build
adds its own source (RCC `AHB1ENR`) and lists it in CMake instead.

Native tests: `firmware/test/native/tests/test_stm32_tim_driver.cpp` runs the
helper on a register shim.
