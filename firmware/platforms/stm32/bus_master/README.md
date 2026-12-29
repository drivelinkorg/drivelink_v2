# bus_master on STM32

The H723's implementation of
[`bus_master`](../../../components/bus_master/README.md)
(multi_controller/D-163, multi_controller/D-164). The bus modules (`bus.i2c`,
`bus.spi`, `imu.i2c` and `link.aux`) call it. The ESP32-S3's is
[`bus_master_idf`](../../esp_idf/bus_master_idf/README.md).

| File | What it does |
|---|---|
| [`src/gpio.cpp`](src/gpio.cpp) | Pin checks, error values and the `Boot0` output |
| [`src/i2c.cpp`](src/i2c.cpp) | `I2cMaster` on the [I2C v2 driver](../i2c_v2/README.md) |
| [`src/spi.cpp`](src/spi.cpp) | `SpiMaster` on the [H7 SPI DMA driver](../spi_h7/README.md) |

## Pins

- Pins are `hwcaps` pin codes. A pin is valid when the MCU table that the target
  set with `stm32_module_adapters::setMcu()` lists it.
- A bus pin also needs an alternate function for its role on the unit asked for
  (for example PB8 as `I2cScl` of I2C1, AF4), found with
  `stm32_module_adapters::findAltFunctions()`.
- The module checkers refuse a pin the board uses for something else before
  `open()` runs.

## Errors

Negative errno codes, as in the other STM32 drivers:

| Call | Value |
|---|---|
| `invalidPinError()`, a refused unit, pin, rate or slot count | `-22` |
| `unavailablePortError()`, a unit or master already open | `-16` |
| A third open SPI master, or no memory for a slot or device record | `-12` |

- An I2C transfer that ends in a NACK or an arbitration loss reports
  `I2cFailure::Aborted`; one that runs out of time reports
  `I2cFailure::Timeout`.
- A bus error (BERR) does not end the transfer: the driver clears and counts it
  (ES0491 2.18.2, multi_controller/D-164).

## I2C

- One driver per unit number, I2C1 to I2C5. After claiming the unit, `open()`
  sets SDA and SCL to their open-drain alternate function before enabling the
  peripheral. The internal pull-up is weak; the bench adds 2 kΩ to 3V3 on each
  line (multi_controller/D-166).
- `add()` turns the device's clock into a `TIMINGR` value for the 120 MHz kernel
  clock (`stm32_i2c::i2cTiming`). Fast-mode Plus is refused.
- `transfer()` takes the timestamp just before it calls the driver. The time
  from that call to START on the wire, `kI2cCallToRequestUs`, is an estimate of
  5 µs, not a measurement.
- `clearLines()` runs only while the master is closed. It drives the two pins as
  GPIO open-drain outputs and clocks SCL with `clockI2cClear`.

## SPI

- Two masters can be open at once, on SPI1 to SPI5. SPI6 sits on BDMA and is not
  in the driver's unit table, so `open(6, …)` is refused.
- Each slot's transmit and receive buffers come from a static pool in `.dma_bss`
  (multi_controller/D-46): 2 masters × 4 slots × 2 × 288 B = 4608 B. The only
  heap use is the slot records (`kHeapBytes`). `.dma_bss` is not cacheable, so
  no cache maintenance is needed or made.
- `queue()` and `poll()` never block or allocate: `queue()` copies the bytes
  into the slot's buffer and starts the DMA, and `poll()` reads the result.
- `queue()` can limit one transfer's clock (a ROM recovery's); the next one runs
  at the unit's own again.
- Teardown gives outstanding transfers a single 20 ms elapsed deadline. It
  checks once per scheduler tick, so the final sleep can add up to one tick
  (10 ms on the H723), plus scheduling latency.
- Removing a slot releases its chip select to high impedance. An active slot
  that never drains keeps its unit and DMA buffers reserved until reset.

## BOOT0

`Boot0::open()` drives the pin low as a push-pull output, `set()` raises or
lowers it for a ROM recovery, and `reset()` puts it back to analog. `kNoGpio`
means no BOOT0 line.

## Tests

`firmware/test/native/tests/test_stm32_joining.cpp` runs this layer with the
drivers underneath on the [H723 register model](../../../test/native/tests/stm32_model/README.md)
and the real pin table:

- each pin's alternate function, and the refused pins and units;
- I2C transfers with the device's own timing, the failure kinds and the counts;
- a stuck SDA freed by clocking, and lines that stay low;
- SPI exchanges, DMA errors, the DMA buffers of two masters, a third refused, and
  a close whose transfer never ends;
- BOOT0.

It also builds in `fw-h723` and runs on the bench.
