# STM32 GPIO helper

`stm32_gpio` sets up and drives single pins named by their `hwcaps` STM32
code (port index in the high nibble, pin number in the low nibble). The TIM
driver uses it for timer pins, the module backends for the DIR output, and
the bus drivers (M11) for I2C, SPI, chip-select and reset pins.

- `setAlternate()` hands a pin to a peripheral with the chosen pull, drive
  and speed (push-pull at medium speed by default; I2C pins are open-drain,
  SPI pins high speed). It switches the mode last, so the peripheral's
  output must already sit at its idle level.
- `setOutput()` writes the level through BSRR before switching to push-pull
  output mode, so the pin never shows the other level.
- `setOpenDrain()` does the same for an open-drain output (true releases
  the line), used by the aux reset line and the I2C bus clear.
- `setAnalog()` returns a pin to its reset state: analog, no pull, high-Z.
- `write()` uses BSRR and `read()` reads IDR. Both are atomic and safe in
  any context.

Configuration is a read-modify-write of registers the port's 16 pins share,
so each call masks interrupts (PRIMASK) for a few dozen cycles. That makes
it atomic against other tasks on a single-core MCU. Call it at setup time
only.

`stm32_gpio/irq_mask.hpp` holds that PRIMASK scope guard, `IrqMask`
(restores the previous mask, so it nests). The flash driver and the SPI v1
slave use it too; it lives here because the STM32 drivers already link this
library.

Two more headers serve the slave drivers (`spi_v1_slave/`, `i2c_v1_slave/`)
for the same reason: `stm32_gpio/irq_enable.hpp` sets an interrupt's
priority, clears it and enables it, and `stm32_gpio/unit_clock.hpp` turns a
unit's RCC clock on (read back) and pulses its reset, from the addresses in
the drivers' unit tables.

The register layout is the same on every STM32 since the F2; only the port
clock differs. `src/gpio.cpp` is common and takes the port clock register
from `src/family/<family>/gpio_family.hpp`: RCC `AHB4ENR` on the H7, RCC
`AHB1ENR` on the F4. The target sets `DRIVELINK_STM32_FAMILY` (`h7` or `f4`)
before adding this directory, and its `config/stm32_device.h` names the CMSIS
device header.

Native tests: `firmware/test/native/tests/test_stm32_tim_driver.cpp` runs the
helper on an H7 register shim, and `test_stm32_f4_tim_driver.cpp` on the F4
register layout.
