# STM32 H7 SPI master

`stm32_spi` drives the H7 SPI IP (SPI1 to SPI5 on the H723) as a DMA master
with GPIO chip selects and a queue of up to four slots (multi_controller/D-164). It owns one
unit per `Master`; the caller sets SCK, MOSI and MISO to their alternate
function (`stm32_gpio`) and gives each slot its buffers.

## Parts

- `spi_math` (`include/stm32_spi/spi_math.hpp`) is pure arithmetic with
  native tests. `spiDivider(kernel_hz, max_hz)` picks the fastest MBR divider
  (/2 to /256) whose rate is at or below `max_hz`, so the bus never runs
  faster than asked.
- `master` (`include/stm32_spi/master.hpp`) is the slot queue and the
  transfer, completed from the SPI's EOT interrupt at priority 6.
- The unit table (`src/spi_units_<line>.cpp`) lists each unit's register
  base, bus enable bit, kernel clock, IRQ and its fixed DMA1/DMA2 RX and TX
  streams with their DMAMUX1 request numbers. The target names the file in
  `DRIVELINK_STM32_SPI_UNITS` (the H723 uses `spi_units_h72x.cpp`) and the
  FreeRTOS library in `DRIVELINK_STM32_SPI_RTOS`. The table checks the
  driver's register names (`priv_include/stm32_spi/spi_regs.hpp`) against
  CMSIS. SPI6 sits on BDMA and is not in it: `open(6, …)` is refused.
- `os_stm32.cpp` is the time source (`core_os::nowUs`, DWT cycle count),
  the DMA-region check (`.dma_bss`) and the one-tick sleep for `drain()`.
- `setClocks(spi123_hz, spi45_hz)` gives the kernel clocks from the clock
  summary at boot; a unit whose clock is 0 is refused.

## A transfer

`queue(slot, len, error)` puts a slot in the queue and returns at once. If
the unit is idle the transfer starts there; otherwise the EOT interrupt of
the one before starts it. `poll(slot)` reports pending, or the result once.

- Buffers must lie in `.dma_bss` (multi_controller/D-46), checked by `addSlot()`, and the
  driver makes no cache-maintenance calls: that region is not cached.
- Each transfer: clear the flags, CFG1 (8-bit, FIFO threshold 1, CRCSIZE at
  its reset value per ES0491 §2.21.4), CFG2 (master, software NSS, CPOL and
  CPHA from the slot's mode), TSIZE, then the order RM0468 gives: RX stream,
  RXDMAEN, TX stream, TXDMAEN, EOTIE, CS low, the start timestamp, one SCK
  period of setup, SPE, CSTART.
- At EOT: interrupts off before SPE is cleared (ES0491 §2.21.3), the RX
  stream drained, one SCK period of hold (§2.21.5), then SPE off and CS
  high. The unit stays disabled between transfers (§2.21.1).
- A DMA transfer error, or an EOT before the RX stream has drained, fails the
  slot with `kErrIo` and counts in `dmaErrors()`. The queue goes on.
- A busy slot (queued or in the hardware) makes `queue()` return false with
  no error. `queue()` and `poll()` never block or allocate.
- `close()` refuses while a transfer runs. `drain(timeout_ms)` uses an
  elapsed deadline and checks once per scheduler tick, so the final sleep
  can add up to one tick plus scheduling latency. `removeSlot()` takes a
  queued slot out without disturbing the order and returns its CS pin to
  analog mode (high impedance). A successful `close()` releases any CS
  pins still owned by the driver.

## Tests

- `firmware/test/native/tests/test_stm32_spi_math.cpp`: the divider.
- `firmware/test/native/tests/test_stm32_spi_driver.cpp`: the driver and
  the GPIO helper on a register model (`tests/stm32_spi_shim`): the open
  values, the DMA addresses and lengths, the chip-select order and
  timestamp, two slots back to back, a busy slot, close while pending, DMA
  errors on both flag registers, and SPI6 refused.
