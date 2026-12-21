# STM32 slave buffers

`stm32_slave_buffers` is the buffer ownership the STM32 slave drivers share:
the [SPI v1 slave](../spi_v1_slave/README.md) (aux_controller/D-17) and the
[I2C v1 target](../i2c_v1_slave/README.md) (aux_controller/D-18). Pure C++20, with no
registers, CMSIS or RTOS headers, and tested natively.

- `SlaveBuffers`: who owns each of two TX and two RX buffers. TX: one in
  flight (the driver's, never written), one the task writes
  (`beginWrite()`, `commitWrite()`); the next arm sends the newest committed
  one, or the one in flight again. RX: one in flight, one handed to the task
  (`take()`, `release()`); a frame the task hasn't taken by the next one is
  replaced, or dropped while the task holds the other buffer (an overrun).
- `fillTx()`: copies a reply into a TX buffer and zero-fills the rest; it
  returns the length the SPI slave's DMA streams run.

A driver calls it from its interrupts and, with interrupts masked, from its
task; nothing blocks or allocates. Where an exchange "ends" is the driver's:
the rising NSS edge on SPI, the read-address match on I2C.

Tests: `firmware/test/native/tests/test_stm32_slave_buffers.cpp`.
