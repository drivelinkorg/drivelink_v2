# Master bus interfaces

The target provides implementations of the interfaces in `include/bus_master/`.
The bus modules reserve ports and budget loop time. A `bus.i2c` instance uses
one master for its aux and sensor clients. The BNO055 adapter handles sensor
register addressing and settling through that bus.

- `I2cMaster` opens a controller, attaches addressed devices and runs bounded
  write or write-then-read transfers. Callers remove devices before closing
  the controller, including during recovery. They keep ownership of the port
  through a close, line clear and reopen. A failure carries the platform's raw
  error for v12 diagnostics. A caller can also collect per-transfer BERR and
  controller reset counts on STM32.
- `SpiMaster` owns the queued transaction, DMA storage and chip-select time
  capture. A caller adds each slot at setup and keeps at most one transaction
  pending per slot. Queue and poll have zero wait. The received span remains
  valid until that slot queues again or closes. `dmaErrors()` reports the
  STM32 driver's count for the current or most recent open.
- `Boot0` holds the optional output low until reset or destruction. Pin
  checks and electrical operations are supplied by the platform.
- Each platform also supplies `sleepMs()` (a bounded task sleep for the
  BNO055's settling waits; both mains build the shared FreeRTOS one,
  [`sleep_freertos.cpp`](backend/freertos/src/sleep_freertos.cpp)) and `kI2cCallToRequestUs`, the time from an I2C
  transfer call to its START, which `bus.i2c` adds to the call time.

See the [ESP-IDF implementation](../../platforms/esp_idf/bus_master_idf/README.md),
the [STM32 implementation](../../platforms/stm32/bus_master/README.md)
and the [auxiliary bus policies](../mod_bus/README.md).
