# STM32 slave buffers

`stm32_slave_buffers` is the buffer ownership the STM32 slave drivers share: the
[SPI v1 slave](../spi_v1_slave/README.md) (aux_controller/D-17) and the
[I2C v1 target](../i2c_v1_slave/README.md) (aux_controller/D-18). It is pure
C++20 with no registers, CMSIS or RTOS headers
([`slave_buffers.hpp`](include/stm32_slave_buffers/slave_buffers.hpp)).

## Contracts

`SlaveBuffers` says who owns each of two TX and two RX buffers.

- **TX:** one is in flight (the driver's, never written) and the task writes the
  other (`beginWrite()`, `commitWrite()`). The next arm sends the newest committed
  one, or the one in flight again.
- **RX:** one is in flight and one is handed to the task (`take()`,
  `release()`). A frame the task hasn't taken by the next one is replaced, or
  the new one is dropped while the task holds the other buffer. Both are
  overruns.

`fillTx()` copies a reply into a TX buffer and zero-fills the rest. It returns
the length the SPI slave's DMA streams run.

## Constraints

- A driver calls it from its interrupts and, with interrupts masked, from its
  task. Nothing blocks or allocates.
- The driver decides where an exchange "ends": the rising NSS edge on SPI, the
  read-address match on I2C.

## Tests

`firmware/test/native/tests/test_stm32_slave_buffers.cpp`.
