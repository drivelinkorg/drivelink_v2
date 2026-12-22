# Master bus interfaces

The I2C and SPI master interfaces ([`include/bus_master/`](include/bus_master/))
that the [bus modules](../mod_bus/README.md) use and each platform implements:
[ESP-IDF](../../platforms/esp_idf/bus_master_idf/README.md),
[STM32](../../platforms/stm32/bus_master/README.md). The bus modules reserve
ports and budget loop time; a `bus.i2c` instance uses one master for its aux and
sensor clients.

**`I2cMaster`** opens a controller, attaches addressed devices and runs bounded
write or write-then-read transfers.

- Callers remove devices before closing the controller, including during
  recovery. They keep ownership of the port through a close, line clear and
  reopen.
- A failure carries the platform's raw error for diagnostics. A caller can also
  collect per-transfer BERR and controller reset counts on STM32.

**`SpiMaster`** owns the queued transaction, DMA storage and chip-select time
capture.

- A caller adds each slot at setup and keeps at most one transaction pending per
  slot. Queue and poll have zero wait.
- The received span remains valid until that slot queues again or closes.
- `dmaErrors()` reports the STM32 driver's count for the current or most recent
  open.

**`Boot0`** holds the optional output low until reset or destruction. Pin checks
and electrical operations are supplied by the platform.

**Each platform also supplies:**

- `sleepMs()`, a bounded task sleep for a sensor's settling waits. Both mains
  build the shared FreeRTOS one,
  [`sleep_freertos.cpp`](backend/freertos/src/sleep_freertos.cpp).
- `kI2cCallToRequestUs`, the time from an I2C transfer call to its START, which
  `bus.i2c` adds to the call time.
