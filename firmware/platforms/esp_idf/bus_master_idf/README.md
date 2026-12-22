# ESP-IDF master buses

The ESP32-S3 main controller's implementation of the
[shared bus interfaces](../../../components/bus_master/README.md): ESP-IDF
handles, GPIO and timeout conversion. It returns the original ESP-IDF error
values.

**I2C**

- Write-then-read uses a repeated START.
- Each driver wait rounds up to whole ticks and adds one tick.
- Line clearing uses bounded open-drain clocks and leaves the lines released.
- The [bus module](../../../components/mod_bus/README.md#i2c-recovery) owns the
  recovery schedule and retains its claim while the controller and peer handles
  reopen.

**SPI**

- It opens the unit its caller names (2 or 3: SPI2 or SPI3), refusing more chip
  selects than that unit has.
- It allocates DMA storage during setup, queues and retires with zero wait
  during a tick, and reports the matching falling chip-select edge when
  available.
- After the owner stops, teardown briefly waits for active DMA. It retains
  storage the driver still owns if teardown fails.
