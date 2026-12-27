# STM32 GPIO helper

`stm32_gpio` sets up and drives single pins named by their `hwcaps` STM32 code:
port index in the high nibble, pin number in the low nibble. The TIM driver,
the module backends, the bus drivers and the slaves use it for timer, DIR, bus,
chip-select and reset pins.

## Pins

[`gpio.hpp`](include/stm32_gpio/gpio.hpp):

- `setAlternate()` hands a pin to a peripheral with the chosen pull, drive and
  speed: push-pull at medium speed by default, open-drain for I2C. It switches
  the mode last, so the peripheral's output must already sit at its idle level.
- `setOutput()` writes the level through BSRR before switching to push-pull
  output mode, so the pin never shows the other level.
- `setOpenDrain()` does the same for an open-drain output, where true releases
  the line. The aux reset line and the I2C bus clear use it.
- `setAnalog()` returns a pin to its reset state: analog, no pull, high-Z.
- `setSpeed()` changes only the output speed (OSPEEDR) of a pin in any mode.
- `write()` uses BSRR and `read()` reads IDR. Both are atomic and safe in any
  context.

## Constraints

- Configuration is a read-modify-write of registers that the port's 16 pins
  share, so each call masks interrupts (PRIMASK) for a few dozen cycles. That
  makes it atomic against other tasks on a single-core MCU.
- Call the mode setters at setup time only. `setSpeed()` may also run on a live pin, in
  a loop tick.

## Compensation cell

[`compensation.hpp`](include/stm32_gpio/compensation.hpp): `enableCompensation()` turns on
the I/O compensation cell, which the two upper speeds are rated with. It can be repeated,
never waits for the cell's ready flag, and nothing turns the cell off again.

| Family | Register | Clocks it turns on |
|---|---|---|
| H7 | `SYSCFG_CCCSR` EN. CS and HSLV stay 0 | CSI and SYSCFG. RM0468 doesn't name the cell's clock; CSI comes from RM0455, for the same cell in the STM32H7A3 |
| F4 | `SYSCFG_CMPCR` CMP_PD | SYSCFG |

## Shared driver helpers

They live here because the STM32 drivers already link this library.

| Header | Holds | Used by |
|---|---|---|
| [`irq_mask.hpp`](include/stm32_gpio/irq_mask.hpp) | `IrqMask`, the PRIMASK scope guard. It restores the previous mask, so it nests | This helper, the H7 flash driver, the TIM, SPI, I2C and USART drivers, both slaves |
| [`irq_enable.hpp`](include/stm32_gpio/irq_enable.hpp) | Sets an interrupt's priority, clears it and enables it | The SPI, I2C and USART drivers, both slaves |
| [`unit_clock.hpp`](include/stm32_gpio/unit_clock.hpp) | Turns a unit's RCC clock on (read back) and pulses its reset: `UnitClock` from the bus's registers and the unit's bit, or the free functions from the addresses in a unit table. `readBack()` waits for a register write to arrive | `UnitClock`: the TIM, SPI, I2C and USART drivers. The functions: both slaves; `reg()` also the TIM driver |
| [`unit_table.hpp`](include/stm32_gpio/unit_table.hpp) | `findUnit()` looks a unit number up in a driver's table; `UnitClaims` gives each unit one owner, which the interrupt handlers read | The TIM (`findUnit()` only), SPI, I2C and USART drivers |

## Families

The register layout is the same on every STM32 since the F2; only the port
clock and the compensation cell differ. `src/gpio.cpp` is common and takes that register from
`src/family/<family>/gpio_family.hpp`: RCC `AHB4ENR` on the H7, RCC `AHB1ENR` on
the F4. See [Families](../README.md#families).

## Tests

In `firmware/test/native/tests/`: `test_stm32_tim_driver.cpp` runs the helper on
an H7 register shim, `test_stm32_f4_tim_driver.cpp` on the F4 register layout.
`test_stm32_unit_table.cpp` covers the unit look-up and the claims.
