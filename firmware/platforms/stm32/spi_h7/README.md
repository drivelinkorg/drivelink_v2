# STM32 H7 SPI master

`stm32_spi` drives the H7 SPI IP (SPI1 to SPI5 on the H723) as a DMA master with
GPIO chip selects and a queue of up to four slots (multi_controller/D-164). The
H723's [`bus_master`](../bus_master/README.md) uses it. Each `Master` owns one
unit.

## Source map

| File | Holds |
|---|---|
| [`spi_math.hpp`](include/stm32_spi/spi_math.hpp) | `spiDivider()`, pure arithmetic |
| [`master.hpp`](include/stm32_spi/master.hpp) | The slot queue and the transfer, completed from the SPI's EOT interrupt at priority 6 |
| `src/spi_units_<line>.cpp` | Each unit's register base, bus enable bit, kernel clock, IRQ, and its fixed DMA1/DMA2 RX and TX streams with their DMAMUX1 request numbers |
| [`os_stm32.cpp`](src/os_stm32.cpp) | The time source (`core_os::nowUs`, DWT cycle count), the DMA-region check and the one-tick sleep of `drain()` |

- The target names the unit table in `DRIVELINK_STM32_SPI_UNITS` (the H723 uses
  `spi_units_h72x.cpp`) and the FreeRTOS library in `DRIVELINK_STM32_SPI_RTOS`.
  The table checks the driver's register names
  ([`spi_regs.hpp`](priv_include/stm32_spi/spi_regs.hpp)) against CMSIS.
- SPI6 sits on BDMA and is not in the table: `open(6, …)` is refused.

## Setup

- `setClocks(spi123_hz, spi45_hz)` gives the kernel clocks from the clock
  summary at boot. A unit whose clock is 0 is refused.
- `spiDivider(kernel_hz, max_hz)` picks the fastest MBR divider (/2 to /256)
  whose rate is at or below `max_hz`, so the bus never runs faster than asked.
- The caller sets SCK, MOSI and MISO to their alternate function (`stm32_gpio`)
  and gives each slot its buffers. They must lie in `.dma_bss`
  (multi_controller/D-46), which `addSlot()` checks. That region is not cached,
  so the driver does no cache maintenance.

## Queue

- `queue(slot, len, error)` puts a slot in the queue and returns at once. If the
  unit is idle the transfer starts there; otherwise the EOT interrupt of the one
  before starts it.
- `poll(slot)` reports pending, or the result once.
- A busy slot (queued or in the hardware) makes `queue()` return false with no
  error.
- `queue()` and `poll()` never block or allocate.

## A transfer

1. Clear the flags. Write CFG1 (8-bit, FIFO threshold 1, CRCSIZE at its reset
   value per ES0491 §2.21.4), CFG2 (master, software NSS, CPOL and CPHA from the
   slot's mode) and TSIZE.
2. RX stream, RXDMAEN, TX stream, TXDMAEN, EOTIE. RM0468 §55.4.14 asks for
   RXDMAEN before the RX stream, and for the streams to stop before SPE at a
   close. The driver does neither yet (simulation/D-73).
3. CS low, the start timestamp, one SCK period of setup, SPE, CSTART.
4. At EOT: interrupts off before SPE is cleared (ES0491 §2.21.3), the RX stream
   drained, one SCK period of hold (§2.21.5), then SPE off and CS high. The unit
   stays disabled between transfers (§2.21.1).

A DMA transfer error, or an EOT before the RX stream has drained, fails the slot
with `kErrIo` and counts in `dmaErrors()`. The queue goes on.

## Teardown

- `close()` refuses while a transfer runs. When it succeeds it releases any CS
  pins the driver still owns.
- `drain(timeout_ms)` uses an elapsed deadline and checks once per scheduler
  tick, so the final sleep can add up to one tick plus scheduling latency.
- `removeSlot()` takes a queued slot out without disturbing the order and
  returns its CS pin to analog mode (high impedance). It refuses a slot in the
  hardware.

## Tests

In `firmware/test/native/tests/`:

- `test_stm32_spi_math.cpp`: the divider.
- `test_stm32_spi_driver.cpp`: the driver and the GPIO helper on the
  [H723 register model](../../../test/native/tests/stm32_model/README.md), which holds them to
  RM0468's rules but for the two orders above: the open values, the DMA addresses and lengths, the
  chip-select order and timestamp, two slots back to back, a busy slot, close
  while pending, DMA errors on both flag registers, and SPI6 refused.
